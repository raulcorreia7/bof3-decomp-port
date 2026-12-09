#include "core/sys_stats.h"

#include "platform/platform.h"

#include <algorithm>
#include <chrono>

namespace core
{
namespace
{

constexpr auto kSampleInterval = std::chrono::milliseconds(250);
constexpr double kPercentScale = 100.0;

}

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

    const RawProcessCounters raw = ReadProcessCountersPlatform();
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

}
