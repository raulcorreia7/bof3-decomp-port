#include "core/sys_stats.h"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <system_error>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
// clang-format off
#include <windows.h>
#include <psapi.h>
// clang-format on
#elif defined(__APPLE__)
#include <mach/mach.h>
#elif defined(__linux__)
#include <fstream>
#include <string>
#include <unistd.h>
#endif

namespace core
{
namespace
{

constexpr auto kSampleInterval = std::chrono::milliseconds(250);
constexpr double kPercentScale = 100.0;

struct RawProcessCounters
{
    std::uint64_t rss_bytes = 0U;
    double cpu_time_sec = 0.0;
};

#if defined(_WIN32)

RawProcessCounters ReadRawCounters() noexcept
{
    RawProcessCounters out{};
    const HANDLE process = GetCurrentProcess();

    PROCESS_MEMORY_COUNTERS mem{};
    if (GetProcessMemoryInfo(process, &mem, sizeof(mem)) != 0)
    {
        out.rss_bytes = static_cast<std::uint64_t>(mem.WorkingSetSize);
    }

    FILETIME creation{};
    FILETIME exit_t{};
    FILETIME kernel{};
    FILETIME user{};
    if (GetProcessTimes(process, &creation, &exit_t, &kernel, &user) != 0)
    {
        constexpr double kTicksPerSec = 10000000.0;
        const auto to_u64 = [](FILETIME ft) -> std::uint64_t
        { return (static_cast<std::uint64_t>(ft.dwHighDateTime) << 32U) | ft.dwLowDateTime; };
        out.cpu_time_sec = static_cast<double>(to_u64(kernel) + to_u64(user)) / kTicksPerSec;
    }
    return out;
}

#elif defined(__APPLE__)

RawProcessCounters ReadRawCounters() noexcept
{
    RawProcessCounters out{};
    mach_task_basic_info info{};
    mach_msg_type_number_t count = MACH_TASK_BASIC_INFO_COUNT;
    if (task_info(mach_task_self(), MACH_TASK_BASIC_INFO, reinterpret_cast<task_info_t>(&info),
                  &count) == KERN_SUCCESS)
    {
        out.rss_bytes = static_cast<std::uint64_t>(info.resident_size);
    }

    task_thread_times_info times{};
    mach_msg_type_number_t times_count = TASK_THREAD_TIMES_INFO_COUNT;
    if (task_info(mach_task_self(), TASK_THREAD_TIMES_INFO, reinterpret_cast<task_info_t>(&times),
                  &times_count) == KERN_SUCCESS)
    {
        constexpr double kMicrosPerSec = 1000000.0;
        const double user_s = static_cast<double>(times.user_time.seconds) +
                              (static_cast<double>(times.user_time.microseconds) / kMicrosPerSec);
        const double sys_s = static_cast<double>(times.system_time.seconds) +
                             (static_cast<double>(times.system_time.microseconds) / kMicrosPerSec);
        out.cpu_time_sec = user_s + sys_s;
    }
    return out;
}

#elif defined(__linux__)

std::uint64_t ReadLinuxRssBytes() noexcept
{
    std::ifstream statm("/proc/self/statm");
    std::uint64_t total_pages = 0U;
    std::uint64_t rss_pages = 0U;
    if (!(statm >> total_pages >> rss_pages))
    {
        return 0U;
    }
    const long page_size = sysconf(_SC_PAGESIZE);
    if (page_size <= 0)
    {
        return 0U;
    }
    return rss_pages * static_cast<std::uint64_t>(page_size);
}

std::string_view NextSpaceToken(std::string_view& rest) noexcept
{
    while (!rest.empty() && rest.front() == ' ')
    {
        rest.remove_prefix(1U);
    }
    const std::size_t sp = rest.find(' ');
    if (sp == std::string_view::npos)
    {
        const std::string_view field = rest;
        rest = {};
        return field;
    }
    const std::string_view field = rest.substr(0U, sp);
    rest.remove_prefix(sp + 1U);
    return field;
}

bool ParseU64Token(std::string_view field, std::uint64_t& out) noexcept
{
    if (field.empty())
    {
        return false;
    }
    const auto [end, ec] = std::from_chars(field.data(), field.data() + field.size(), out);
    return ec == std::errc{} && end == field.data() + field.size();
}

double ReadLinuxCpuSeconds() noexcept
{
    std::ifstream stat_file("/proc/self/stat");
    std::string line;
    if (!std::getline(stat_file, line))
    {
        return 0.0;
    }
    const std::size_t rparen = line.rfind(')');
    if (rparen == std::string::npos || rparen + 2U >= line.size())
    {
        return 0.0;
    }
    // After ") ", token 0 is state (field 3); utime is token 11 (field 14), stime is token 12.
    std::string_view rest(line.data() + rparen + 2U, line.size() - (rparen + 2U));
    constexpr int kUtimeToken = 11;
    for (int token = 0; token < kUtimeToken; ++token)
    {
        if (NextSpaceToken(rest).empty())
        {
            return 0.0;
        }
    }
    std::uint64_t utime = 0U;
    std::uint64_t stime = 0U;
    if (!ParseU64Token(NextSpaceToken(rest), utime) || !ParseU64Token(NextSpaceToken(rest), stime))
    {
        return 0.0;
    }
    const long ticks_per_sec = sysconf(_SC_CLK_TCK);
    if (ticks_per_sec <= 0)
    {
        return 0.0;
    }
    return static_cast<double>(utime + stime) / static_cast<double>(ticks_per_sec);
}

RawProcessCounters ReadRawCounters() noexcept
{
    return RawProcessCounters{
        .rss_bytes = ReadLinuxRssBytes(),
        .cpu_time_sec = ReadLinuxCpuSeconds(),
    };
}

#else

RawProcessCounters ReadRawCounters() noexcept
{
    return RawProcessCounters{};
}

#endif

} // namespace

ProcessSystemStats SampleProcessSystemStats() noexcept
{
    static bool s_initialized = false;
    static std::chrono::steady_clock::time_point s_last_wall{};
    static double s_last_cpu_sec = 0.0;
    static ProcessSystemStats s_cached{};

    const auto now = std::chrono::steady_clock::now();
    if (s_initialized && (now - s_last_wall) < kSampleInterval)
    {
        return s_cached;
    }

    const RawProcessCounters raw = ReadRawCounters();
    s_cached.rss_bytes = raw.rss_bytes;
    if (s_initialized)
    {
        const double wall_sec = std::chrono::duration<double>(now - s_last_wall).count();
        if (wall_sec > 0.0 && raw.cpu_time_sec >= s_last_cpu_sec)
        {
            const double pct = ((raw.cpu_time_sec - s_last_cpu_sec) / wall_sec) * kPercentScale;
            s_cached.cpu_usage_pct = static_cast<float>(std::max(0.0, pct));
        }
    }
    s_last_wall = now;
    s_last_cpu_sec = raw.cpu_time_sec;
    s_initialized = true;
    return s_cached;
}

} // namespace core
