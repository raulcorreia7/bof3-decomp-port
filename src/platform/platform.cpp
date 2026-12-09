#include "platform/platform.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <ios>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#if CORE_PLATFORM_LINUX
#include <chrono>
#include <csignal>
#include <cxxabi.h>
#include <elf.h>
#include <execinfo.h>
#include <fcntl.h>
#include <link.h>
#include <linux/prctl.h>
#include <pthread.h>
#include <stdio.h> // NOLINT(modernize-deprecated-headers)
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/uio.h>
#include <thread>
#include <time.h> // NOLINT(modernize-deprecated-headers)
#include <ucontext.h> // IWYU pragma: keep
#include <unistd.h>
#elif CORE_PLATFORM_MACOS
#include <mach-o/dyld.h>
#include <mach-o/loader.h>

#include <csignal>
#include <execinfo.h>
#include <fcntl.h>
#include <mach/mach.h>
#include <stdio.h> // NOLINT(modernize-deprecated-headers)
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#elif CORE_PLATFORM_WINDOWS
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
// clang-format off
#include <windows.h>
#include <psapi.h>
// clang-format on
#include <direct.h>
#include <fcntl.h>
#include <io.h>
#include <sys/stat.h>
#else
#include <fcntl.h>
#include <stdio.h> // NOLINT(modernize-deprecated-headers)
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#if CORE_PLATFORM_LINUX && (CORE_COMPILER_GCC || CORE_COMPILER_CLANG)
// NOLINTBEGIN(bugprone-reserved-identifier,readability-identifier-naming)
extern "C" void __sanitizer_set_death_callback(void (*callback)()) __attribute__((weak));
// NOLINTEND(bugprone-reserved-identifier,readability-identifier-naming)
#endif

namespace core
{

#if CORE_PLATFORM_LINUX
// NOLINTBEGIN(bugprone-reserved-identifier,readability-identifier-naming)
extern "C" const char __executable_start;
extern "C" const char etext;

// NOLINTEND(bugprone-reserved-identifier,readability-identifier-naming)
#endif

namespace
{

constexpr std::size_t kMaxStack = 32;
constexpr int kHexDigitsPerByte = 2;
constexpr std::size_t kHexAddrChars = sizeof(std::uintptr_t) * kHexDigitsPerByte;
constexpr std::size_t kHexFramingChars = 3U;
constexpr std::size_t kHexLineSize = kHexAddrChars + kHexFramingChars;
constexpr unsigned kHexShiftBits = 4U;
constexpr std::uintptr_t kHexNibbleMask = 0xFU;
constexpr std::string_view kHexDigits = "0123456789ABCDEF";

std::atomic<CrashHandlerFn> s_crash_handler{nullptr};

void FormatHexAddress(std::uintptr_t addr, std::span<char> out) noexcept
{
    if (out.size() < kHexLineSize)
    {
        return;
    }
    out[0] = '0';
    out[1] = 'x';
    for (std::size_t i = 0; i < kHexAddrChars; ++i)
    {
        const unsigned shift = static_cast<unsigned>(kHexAddrChars - 1U - i) * kHexShiftBits;
        out[2U + i] = kHexDigits[(addr >> shift) & kHexNibbleMask];
    }
    out[2U + kHexAddrChars] = '\n';
}

#if CORE_PLATFORM_LINUX
constexpr std::size_t kScanWords = 2048;
constexpr int kSampleAttempts = 100;
constexpr int kSampleWaitMs = 10;

std::array<std::uintptr_t, kMaxStack> s_hang_stack{};
std::atomic<int> s_hang_depth{-1};
pthread_t s_game_thread{};
std::atomic<std::uintptr_t> s_hang_esp{0};

void SampleStack([[maybe_unused]] int signal, [[maybe_unused]] siginfo_t* info, void* context)
{
#if CORE_ARCH_X64
    const auto& regs = static_cast<ucontext_t*>(context)->uc_mcontext.gregs;
    s_hang_stack[0] = static_cast<std::uintptr_t>(regs[REG_RIP]);
    s_hang_esp = static_cast<std::uintptr_t>(regs[REG_RSP]);
    s_hang_depth = 1;
#elif CORE_ARCH_X86
    const auto& regs = static_cast<ucontext_t*>(context)->uc_mcontext.gregs;
    s_hang_stack[0] = static_cast<std::uintptr_t>(regs[REG_EIP]);
    s_hang_esp = static_cast<std::uintptr_t>(regs[REG_ESP]);
    s_hang_depth = 1;
#else
    (void)context;
    s_hang_depth = 0;
#endif
}

std::size_t ScanStackFromSp(std::uintptr_t pc, std::uintptr_t sp,
                            std::span<std::uintptr_t> out) noexcept
{
    if (out.empty())
    {
        return 0U;
    }
    std::size_t depth = 0U;
    if (pc != 0U)
    {
        out[depth++] = pc;
    }
    if (sp == 0U || depth >= out.size())
    {
        return depth;
    }
    std::array<std::uintptr_t, kScanWords> words{};
    iovec local{.iov_base = words.data(), .iov_len = sizeof(words)};
    iovec remote{.iov_base = reinterpret_cast<void*>(sp), .iov_len = sizeof(words)};
    const auto read = process_vm_readv(getpid(), &local, 1, &remote, 1, 0);
    const auto text_begin = reinterpret_cast<std::uintptr_t>(&__executable_start);
    const auto text_end = reinterpret_cast<std::uintptr_t>(&etext);
    const auto count = read > 0 ? static_cast<std::size_t>(read) / sizeof(std::uintptr_t) : 0U;
    for (std::size_t i = 0; i < count && depth < out.size(); ++i)
    {
        if (words[i] >= text_begin && words[i] < text_end)
        {
            out[depth++] = words[i];
        }
    }
    return depth;
}

void ScanHangStack()
{
    const std::size_t depth = ScanStackFromSp(s_hang_stack[0], s_hang_esp.load(), s_hang_stack);
    s_hang_depth = static_cast<int>(depth);
}
#endif

#if CORE_PLATFORM_LINUX || CORE_PLATFORM_MACOS
constexpr std::size_t kAltStackBytes = std::size_t{64U} * 1024U;
constexpr std::array<int, 5> kCrashSignals = {SIGSEGV, SIGABRT, SIGFPE, SIGILL, SIGBUS};

std::array<char, kAltStackBytes> s_alt_stack{};
bool s_alt_stack_installed = false;

const char* SignalName(int sig) noexcept
{
    switch (sig)
    {
    case SIGSEGV:
        return "SIGSEGV";
    case SIGABRT:
        return "SIGABRT";
    case SIGFPE:
        return "SIGFPE";
    case SIGILL:
        return "SIGILL";
    case SIGBUS:
        return "SIGBUS";
    default:
        return "SIGNAL";
    }
}

std::uintptr_t ContextPc(void* context) noexcept
{
#if CORE_PLATFORM_LINUX && CORE_ARCH_X64
    if (context != nullptr)
    {
        const auto& regs = static_cast<ucontext_t*>(context)->uc_mcontext.gregs;
        return static_cast<std::uintptr_t>(regs[REG_RIP]);
    }
#elif CORE_PLATFORM_LINUX && CORE_ARCH_X86
    if (context != nullptr)
    {
        const auto& regs = static_cast<ucontext_t*>(context)->uc_mcontext.gregs;
        return static_cast<std::uintptr_t>(regs[REG_EIP]);
    }
#else
    (void)context;
#endif
    return 0U;
}

#if CORE_PLATFORM_LINUX
std::uintptr_t ContextSp([[maybe_unused]] void* context) noexcept
{
#if CORE_ARCH_X64
    if (context != nullptr)
    {
        const auto& regs = static_cast<ucontext_t*>(context)->uc_mcontext.gregs;
        return static_cast<std::uintptr_t>(regs[REG_RSP]);
    }
#elif CORE_ARCH_X86
    if (context != nullptr)
    {
        const auto& regs = static_cast<ucontext_t*>(context)->uc_mcontext.gregs;
        return static_cast<std::uintptr_t>(regs[REG_ESP]);
    }
#endif
    return 0U;
}
#endif

void CrashSignalEntry(int sig, [[maybe_unused]] siginfo_t* info, void* context)
{
    std::array<std::uintptr_t, kMaxStack> frames{};
#if CORE_PLATFORM_LINUX
    const std::size_t count = ScanStackFromSp(ContextPc(context), ContextSp(context), frames);
#else
    std::size_t count = 0U;
    if (const std::uintptr_t pc = ContextPc(context); pc != 0U)
    {
        frames[count++] = pc;
    }
    count += CaptureCurrentStack(std::span<std::uintptr_t>(frames).subspan(count));
#endif
    if (CrashHandlerFn fn = s_crash_handler.load(std::memory_order_acquire))
    {
        fn(SignalName(sig), std::span<const std::uintptr_t>(frames.data(), count));
    }
    std::raise(sig);
}
#endif

#if CORE_PLATFORM_LINUX && (CORE_COMPILER_GCC || CORE_COMPILER_CLANG)
void OnSanitizerDeath()
{
    std::array<std::uintptr_t, kMaxStack> frames{};
    const auto sp = reinterpret_cast<std::uintptr_t>(frames.data());
    const std::size_t count = ScanStackFromSp(0U, sp, frames);
    if (CrashHandlerFn fn = s_crash_handler.load(std::memory_order_acquire))
    {
        fn("sanitizer", std::span<const std::uintptr_t>(frames.data(), count));
    }
}
#endif

#if CORE_PLATFORM_WINDOWS
LONG WINAPI WindowsCrashFilter([[maybe_unused]] EXCEPTION_POINTERS* info)
{
    std::array<std::uintptr_t, kMaxStack> frames{};
    const std::size_t count = CaptureCurrentStack(frames);
    if (CrashHandlerFn fn = s_crash_handler.load(std::memory_order_acquire))
    {
        fn("exception", std::span<const std::uintptr_t>(frames.data(), count));
    }
    return EXCEPTION_CONTINUE_SEARCH;
}
#endif

}

bool IsStderrTty()
{
#if CORE_PLATFORM_WINDOWS
    return false;
#else
    return isatty(STDERR_FILENO) != 0;
#endif
}

void RecordObservedThread()
{
#if CORE_PLATFORM_LINUX
    s_game_thread = pthread_self();
    s_hang_depth = -1;
#endif
}

std::span<const std::uintptr_t> SampleObservedThreadStack()
{
#if CORE_PLATFORM_LINUX
    struct sigaction action{};
    action.sa_sigaction = SampleStack;
    action.sa_flags = SA_SIGINFO;
    sigaction(SIGPROF, &action, nullptr);
    pthread_kill(s_game_thread, SIGPROF);
    for (int i = 0; i < kSampleAttempts && s_hang_depth.load() < 0; ++i)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(kSampleWaitMs));
    }
    if (s_hang_depth.load() > 0)
    {
        ScanHangStack();
    }
    const int depth = s_hang_depth.load();
    return depth > 0 ? std::span<const std::uintptr_t>(s_hang_stack.data(),
                                                       static_cast<std::size_t>(depth))
                     : std::span<const std::uintptr_t>{};
#else
    return {};
#endif
}

std::size_t CaptureCurrentStack(std::span<std::uintptr_t> out) noexcept
{
    if (out.empty())
    {
        return 0U;
    }
#if CORE_PLATFORM_LINUX || CORE_PLATFORM_MACOS
    std::array<void*, kMaxStack> raw{};
    const int want = static_cast<int>(std::min(out.size(), raw.size()));
    const int got = backtrace(raw.data(), want);
    const std::size_t count = got > 0 ? static_cast<std::size_t>(got) : 0U;
    for (std::size_t i = 0; i < count; ++i)
    {
        out[i] = reinterpret_cast<std::uintptr_t>(raw[i]);
    }
    return count;
#elif CORE_PLATFORM_WINDOWS
    std::array<void*, kMaxStack> raw{};
    const auto want = static_cast<USHORT>(std::min(out.size(), raw.size()));
    const USHORT got = CaptureStackBackTrace(0U, want, raw.data(), nullptr);
    for (USHORT i = 0; i < got; ++i)
    {
        out[i] = reinterpret_cast<std::uintptr_t>(raw[i]);
    }
    return static_cast<std::size_t>(got);
#else
    return 0U;
#endif
}

void InstallCrashHandlers(CrashHandlerFn handler)
{
    s_crash_handler.store(handler, std::memory_order_release);
#if CORE_PLATFORM_LINUX || CORE_PLATFORM_MACOS
    std::array<std::uintptr_t, 2> warmup{};
    (void)CaptureCurrentStack(warmup);

    if (!s_alt_stack_installed)
    {
        stack_t ss{};
        ss.ss_sp = s_alt_stack.data();
        ss.ss_size = s_alt_stack.size();
        ss.ss_flags = 0;
        s_alt_stack_installed = (sigaltstack(&ss, nullptr) == 0);
    }
    struct sigaction action{};
    action.sa_sigaction = CrashSignalEntry;
    sigemptyset(&action.sa_mask);
    const unsigned flags = static_cast<unsigned>(SA_SIGINFO) | SA_RESETHAND |
                           (s_alt_stack_installed ? static_cast<unsigned>(SA_ONSTACK) : 0U);
    action.sa_flags = static_cast<int>(flags);
    for (const int sig : kCrashSignals)
    {
        sigaction(sig, &action, nullptr);
    }
#if CORE_PLATFORM_LINUX && (CORE_COMPILER_GCC || CORE_COMPILER_CLANG)
    if (&__sanitizer_set_death_callback != nullptr)
    {
        __sanitizer_set_death_callback(OnSanitizerDeath);
    }
#endif
#elif CORE_PLATFORM_WINDOWS
    SetUnhandledExceptionFilter(WindowsCrashFilter);
#endif
}

void UninstallCrashHandlers()
{
    s_crash_handler.store(nullptr, std::memory_order_release);
#if CORE_PLATFORM_LINUX || CORE_PLATFORM_MACOS
    struct sigaction action{};
    action.sa_handler = SIG_DFL;
    sigemptyset(&action.sa_mask);
    for (const int sig : kCrashSignals)
    {
        sigaction(sig, &action, nullptr);
    }
#elif CORE_PLATFORM_WINDOWS
    SetUnhandledExceptionFilter(nullptr);
#endif
}

bool MakeDirectoryRaw(const char* path) noexcept
{
#if CORE_PLATFORM_WINDOWS
    return _mkdir(path) == 0;
#else
    constexpr mode_t kDirMode = 0755;
    return mkdir(path, kDirMode) == 0;
#endif
}

int OpenWriteFileRaw(const char* path) noexcept
{
#if CORE_PLATFORM_WINDOWS
    return _open(path, _O_CREAT | _O_WRONLY | _O_TRUNC | _O_BINARY, _S_IREAD | _S_IWRITE);
#else
    constexpr mode_t kFileMode = 0644;
    return open(path, O_CREAT | O_WRONLY | O_TRUNC, kFileMode);
#endif
}

void WriteBytesRaw(int fd, std::span<const char> data) noexcept
{
    if (fd < 0)
    {
        return;
    }
    std::size_t offset = 0U;
    while (offset < data.size())
    {
#if CORE_PLATFORM_WINDOWS
        const auto chunk = static_cast<unsigned>(
            std::min<std::size_t>(data.size() - offset, static_cast<std::size_t>(INT_MAX)));
        const int wrote = _write(fd, data.data() + offset, chunk);
#else
        const auto wrote = write(fd, data.data() + offset, data.size() - offset);
#endif
        if (wrote <= 0)
        {
            break;
        }
        offset += static_cast<std::size_t>(wrote);
    }
}

void WriteTextRaw(int fd, std::string_view text) noexcept
{
    WriteBytesRaw(fd, std::span<const char>(text.data(), text.size()));
}

void WriteStderrRaw(std::string_view text) noexcept
{
#if CORE_PLATFORM_WINDOWS
    constexpr int kStderrFd = 2;
    WriteTextRaw(kStderrFd, text);
#else
    WriteTextRaw(STDERR_FILENO, text);
#endif
}

void CloseFileRaw(int fd) noexcept
{
    if (fd < 0)
    {
        return;
    }
#if CORE_PLATFORM_WINDOWS
    (void)_close(fd);
#else
    (void)close(fd);
#endif
}

void WriteStackTraceRaw(int fd, std::span<const std::uintptr_t> stack) noexcept
{
    if (fd < 0 || stack.empty())
    {
        return;
    }
    std::array<char, kHexLineSize> line{};
    for (const std::uintptr_t addr : stack)
    {
        FormatHexAddress(addr, line);
        WriteBytesRaw(fd, line);
    }
}

void SetHighResolutionTimerSlack() noexcept
{
#if CORE_PLATFORM_LINUX
    (void)prctl(PR_SET_TIMERSLACK, 1);
#endif
}

std::FILE* OpenFilePlatform(const std::filesystem::path& file_path, const char* mode)
{
    if (mode == nullptr)
    {
        return nullptr;
    }
#if CORE_PLATFORM_WINDOWS
    std::wstring wmode;
    for (const char* p = mode; *p != '\0'; ++p)
    {
        wmode.push_back(static_cast<wchar_t>(static_cast<unsigned char>(*p)));
    }
    return _wfopen(file_path.c_str(), wmode.c_str());
#else
    return std::fopen(file_path.c_str(), mode);
#endif
}

bool SeekFilePlatform(std::FILE* file, std::int64_t offset) noexcept
{
    if (file == nullptr || offset < 0)
    {
        return false;
    }
#if CORE_PLATFORM_WINDOWS
    return _fseeki64(file, offset, SEEK_SET) == 0;
#else
    return fseeko(file, static_cast<off_t>(offset), SEEK_SET) == 0;
#endif
}

bool ReplaceFileAtomicPlatform(const std::filesystem::path& from, const std::filesystem::path& to,
                               std::string* error_out)
{
#if CORE_PLATFORM_WINDOWS
    if (MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) ==
        0)
    {
        if (error_out != nullptr)
        {
            *error_out = "cannot rename \"" + from.string() + "\" to \"" + to.string() + "\"";
        }
        return false;
    }
    return true;
#else
    std::error_code ec;
    std::filesystem::rename(from, to, ec);
    if (ec)
    {
        if (error_out != nullptr)
        {
            *error_out = "cannot rename \"" + from.string() + "\" to \"" + to.string() +
                         "\": " + ec.message();
        }
        return false;
    }
    return true;
#endif
}

namespace
{

#if CORE_PLATFORM_LINUX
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
#endif

#if CORE_PLATFORM_WINDOWS
RawProcessCounters ReadPlatformCountersImpl() noexcept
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
        constexpr unsigned kHighShift = 32U;
        const auto to_u64 = [](FILETIME ft) -> std::uint64_t
        {
            return (static_cast<std::uint64_t>(ft.dwHighDateTime) << kHighShift) | ft.dwLowDateTime;
        };
        out.cpu_time_sec = static_cast<double>(to_u64(kernel) + to_u64(user)) / kTicksPerSec;
    }
    return out;
}
#elif CORE_PLATFORM_MACOS
RawProcessCounters ReadPlatformCountersImpl() noexcept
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
#elif CORE_PLATFORM_LINUX
RawProcessCounters ReadPlatformCountersImpl() noexcept
{
    return RawProcessCounters{
        .rss_bytes = ReadLinuxRssBytes(),
        .cpu_time_sec = ReadLinuxCpuSeconds(),
    };
}
#else
RawProcessCounters ReadPlatformCountersImpl() noexcept
{
    return RawProcessCounters{};
}
#endif

}

RawProcessCounters ReadProcessCountersPlatform() noexcept
{
    return ReadPlatformCountersImpl();
}

bool LocalTimePlatform(std::time_t seconds, std::tm& out) noexcept
{
#if CORE_PLATFORM_WINDOWS
    return localtime_s(&out, &seconds) == 0;
#else
    return localtime_r(&seconds, &out) != nullptr;
#endif
}

std::int64_t WallClockSecondsPlatform() noexcept
{
    return static_cast<std::int64_t>(std::time(nullptr));
}

namespace
{

#if CORE_PLATFORM_LINUX
constexpr std::size_t kExePathBufSize = 4096U;
constexpr std::size_t kMaxElfNoteBytes = std::size_t{64U} * 1024U;
constexpr std::size_t kNoteAlignBytes = 4U;
constexpr std::size_t kGnuNoteNameBytes = 4U;
constexpr std::uintptr_t kMaxZeroSizeFuncSpan = 0x10000U;
constexpr std::string_view kLowerHexDigits = "0123456789abcdef";

struct ElfFuncSymbol
{
    std::uintptr_t addr = 0U;
    std::uintptr_t size = 0U;
    std::uint32_t name_off = 0U;
};

struct ElfExecRange
{
    std::uintptr_t begin = 0U;
    std::uintptr_t end = 0U;
};

struct ElfImageData
{
    std::string build_id;
    std::uintptr_t min_load_vaddr = 0U;
    bool has_load_vaddr = false;
    bool is_pie = false;
    std::vector<ElfExecRange> exec_ranges;
    std::vector<ElfFuncSymbol> funcs;
    std::string strtab;
};

struct MainModuleSearch
{
    std::uintptr_t module_base = 0U;
    std::uintptr_t module_end = 0U;
    bool found = false;
};

int FindMainModuleCallback(dl_phdr_info* info, [[maybe_unused]] std::size_t size, void* data)
{
    auto* out = static_cast<MainModuleSearch*>(data);
    if (info == nullptr || info->dlpi_phdr == nullptr || out == nullptr)
    {
        return 0;
    }
    std::uintptr_t min_vaddr = std::numeric_limits<std::uintptr_t>::max();
    std::uintptr_t max_vaddr = 0U;
    bool has_load = false;
    for (ElfW(Half) i = 0; i < info->dlpi_phnum; ++i)
    {
        const ElfW(Phdr) & ph = info->dlpi_phdr[i];
        if (ph.p_type != PT_LOAD)
        {
            continue;
        }
        const auto vaddr = static_cast<std::uintptr_t>(ph.p_vaddr);
        min_vaddr = std::min(min_vaddr, vaddr);
        max_vaddr = std::max(max_vaddr, vaddr + static_cast<std::uintptr_t>(ph.p_memsz));
        has_load = true;
    }
    if (has_load)
    {
        const auto bias = static_cast<std::uintptr_t>(info->dlpi_addr);
        out->module_base = bias + min_vaddr;
        out->module_end = bias + max_vaddr;
        out->found = true;
    }
    return 1;
}

std::string ReadProcSelfExePath()
{
    std::array<char, kExePathBufSize> buf{};
    const ssize_t len = readlink("/proc/self/exe", buf.data(), buf.size() - 1U);
    if (len <= 0)
    {
        return {};
    }
    return {buf.data(), static_cast<std::size_t>(len)};
}

constexpr unsigned char ElfSymbolType(unsigned char info) noexcept
{
#if CORE_PTR32
    return ELF32_ST_TYPE(info);
#else
    return ELF64_ST_TYPE(info);
#endif
}

constexpr std::size_t AlignUp4(std::size_t n) noexcept
{
    return (n + (kNoteAlignBytes - 1U)) & ~(kNoteAlignBytes - 1U);
}

bool ReadFileSlice(std::ifstream& in, std::uint64_t file_size, std::uint64_t offset,
                   std::span<char> dst)
{
    if (offset > file_size || dst.size() > (file_size - offset))
    {
        return false;
    }
    in.clear();
    in.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
    if (!in.good())
    {
        return false;
    }
    in.read(dst.data(), static_cast<std::streamsize>(dst.size()));
    return in.gcount() == static_cast<std::streamsize>(dst.size());
}

std::string FormatHexLower(std::span<const char> bytes)
{
    std::string out;
    out.reserve(bytes.size() * 2U);
    for (const char ch : bytes)
    {
        const auto byte = static_cast<unsigned>(static_cast<unsigned char>(ch));
        out.push_back(kLowerHexDigits[(byte >> kHexShiftBits) & kHexNibbleMask]);
        out.push_back(kLowerHexDigits[byte & kHexNibbleMask]);
    }
    return out;
}

std::string ParseBuildIdNote(std::span<const char> bytes)
{
    std::size_t pos = 0U;
    while (pos + sizeof(ElfW(Nhdr)) <= bytes.size())
    {
        ElfW(Nhdr) nhdr{};
        std::memcpy(&nhdr, bytes.data() + pos, sizeof(nhdr));
        pos += sizeof(nhdr);
        const std::size_t name_padded = AlignUp4(static_cast<std::size_t>(nhdr.n_namesz));
        const std::size_t desc_padded = AlignUp4(static_cast<std::size_t>(nhdr.n_descsz));
        if (name_padded > bytes.size() - pos || desc_padded > bytes.size() - pos - name_padded)
        {
            break;
        }
        const bool is_gnu_build_id =
            nhdr.n_type == NT_GNU_BUILD_ID && nhdr.n_namesz == kGnuNoteNameBytes &&
            std::memcmp(bytes.data() + pos, "GNU\0", kGnuNoteNameBytes) == 0;
        if (is_gnu_build_id && nhdr.n_descsz > 0U)
        {
            return FormatHexLower(
                bytes.subspan(pos + name_padded, static_cast<std::size_t>(nhdr.n_descsz)));
        }
        pos += name_padded + desc_padded;
    }
    return {};
}

bool ValidateElfHeader(const ElfW(Ehdr) & ehdr) noexcept
{
    if (std::memcmp(ehdr.e_ident, ELFMAG, SELFMAG) != 0)
    {
        return false;
    }
    const unsigned char expected_class = CORE_PTR32 ? ELFCLASS32 : ELFCLASS64;
    if (ehdr.e_ident[EI_CLASS] != expected_class)
    {
        return false;
    }
    return ehdr.e_phentsize == sizeof(ElfW(Phdr)) && ehdr.e_shentsize == sizeof(ElfW(Shdr));
}

bool ReadElfSegments(std::ifstream& in, std::uint64_t file_size, const ElfW(Ehdr) & ehdr,
                     ElfImageData& out)
{
    out.is_pie = (ehdr.e_type == ET_DYN);
    if (ehdr.e_phnum == 0U || ehdr.e_phoff == 0U)
    {
        return true;
    }
    std::vector<ElfW(Phdr)> phdrs(ehdr.e_phnum);
    const std::span<char> raw(reinterpret_cast<char*>(phdrs.data()),
                              phdrs.size() * sizeof(ElfW(Phdr)));
    if (!ReadFileSlice(in, file_size, ehdr.e_phoff, raw))
    {
        return false;
    }
    for (const ElfW(Phdr) & ph : phdrs)
    {
        if (ph.p_type != PT_LOAD)
        {
            continue;
        }
        const auto vaddr = static_cast<std::uintptr_t>(ph.p_vaddr);
        if (!out.has_load_vaddr || vaddr < out.min_load_vaddr)
        {
            out.min_load_vaddr = vaddr;
            out.has_load_vaddr = true;
        }
        if ((ph.p_flags & PF_X) != 0U && ph.p_memsz > 0U)
        {
            out.exec_ranges.push_back(ElfExecRange{
                .begin = vaddr,
                .end = vaddr + static_cast<std::uintptr_t>(ph.p_memsz),
            });
        }
    }
    return true;
}

bool ReadElfSectionHeaders(std::ifstream& in, std::uint64_t file_size, const ElfW(Ehdr) & ehdr,
                           std::vector<ElfW(Shdr)>& shdrs)
{
    if (ehdr.e_shnum == 0U || ehdr.e_shoff == 0U)
    {
        shdrs.clear();
        return true;
    }
    shdrs.resize(ehdr.e_shnum);
    const std::span<char> raw(reinterpret_cast<char*>(shdrs.data()),
                              shdrs.size() * sizeof(ElfW(Shdr)));
    return ReadFileSlice(in, file_size, ehdr.e_shoff, raw);
}

std::string ReadElfBuildIdFromSections(std::ifstream& in, std::uint64_t file_size,
                                       std::span<const ElfW(Shdr)> shdrs)
{
    for (const ElfW(Shdr) & sh : shdrs)
    {
        if (sh.sh_type != SHT_NOTE || sh.sh_size == 0U || sh.sh_size > kMaxElfNoteBytes)
        {
            continue;
        }
        std::vector<char> note_buf(static_cast<std::size_t>(sh.sh_size));
        if (!ReadFileSlice(in, file_size, sh.sh_offset, note_buf))
        {
            continue;
        }
        std::string id = ParseBuildIdNote(note_buf);
        if (!id.empty())
        {
            return id;
        }
    }
    return {};
}

const ElfW(Shdr) * FindBestSymbolSection(std::span<const ElfW(Shdr)> shdrs) noexcept
{
    const ElfW(Shdr)* dynsym = nullptr;
    for (const ElfW(Shdr) & sh : shdrs)
    {
        if (sh.sh_type == SHT_SYMTAB)
        {
            return &sh;
        }
        if (sh.sh_type == SHT_DYNSYM && dynsym == nullptr)
        {
            dynsym = &sh;
        }
    }
    return dynsym;
}

bool ReadElfFuncSymbols(std::ifstream& in, std::uint64_t file_size,
                        std::span<const ElfW(Shdr)> shdrs, ElfImageData& out)
{
    const ElfW(Shdr)* sym_sec = FindBestSymbolSection(shdrs);
    if (sym_sec == nullptr || sym_sec->sh_entsize != sizeof(ElfW(Sym)) || sym_sec->sh_size == 0U ||
        sym_sec->sh_link >= shdrs.size())
    {
        return false;
    }
    const ElfW(Shdr) & str_sec = shdrs[sym_sec->sh_link];
    if (str_sec.sh_type != SHT_STRTAB || str_sec.sh_size == 0U)
    {
        return false;
    }
    out.strtab.resize(static_cast<std::size_t>(str_sec.sh_size));
    if (!ReadFileSlice(in, file_size, str_sec.sh_offset, out.strtab))
    {
        return false;
    }
    const std::size_t sym_count = static_cast<std::size_t>(sym_sec->sh_size) / sizeof(ElfW(Sym));
    std::vector<ElfW(Sym)> syms(sym_count);
    const std::span<char> sym_raw(reinterpret_cast<char*>(syms.data()),
                                  syms.size() * sizeof(ElfW(Sym)));
    if (!ReadFileSlice(in, file_size, sym_sec->sh_offset, sym_raw))
    {
        return false;
    }
    out.funcs.reserve(sym_count / 2U);
    for (const ElfW(Sym) & sym : syms)
    {
        if (ElfSymbolType(sym.st_info) != STT_FUNC || sym.st_shndx == SHN_UNDEF ||
            sym.st_value == 0U || sym.st_name >= out.strtab.size())
        {
            continue;
        }
        out.funcs.push_back(ElfFuncSymbol{
            .addr = static_cast<std::uintptr_t>(sym.st_value),
            .size = static_cast<std::uintptr_t>(sym.st_size),
            .name_off = static_cast<std::uint32_t>(sym.st_name),
        });
    }
    std::ranges::sort(out.funcs,
                      [](const ElfFuncSymbol& a, const ElfFuncSymbol& b)
                      {
                          if (a.addr != b.addr)
                          {
                              return a.addr < b.addr;
                          }
                          return a.size < b.size;
                      });
    return !out.funcs.empty();
}

bool LoadElfImage(const std::filesystem::path& binary_path, bool load_symbols, ElfImageData& out,
                  std::string& error_out)
{
    std::error_code ec;
    const std::uint64_t file_size = std::filesystem::file_size(binary_path, ec);
    if (ec || file_size < sizeof(ElfW(Ehdr)))
    {
        error_out = "cannot read binary \"" + binary_path.string() + "\"";
        return false;
    }
    std::ifstream in(binary_path, std::ios::binary);
    if (!in.is_open())
    {
        error_out = "cannot open binary \"" + binary_path.string() + "\"";
        return false;
    }
    ElfW(Ehdr) ehdr{};
    if (!ReadFileSlice(in, file_size, 0U,
                       std::span<char>(reinterpret_cast<char*>(&ehdr), sizeof(ehdr))) ||
        !ValidateElfHeader(ehdr))
    {
        error_out = "invalid ELF header in \"" + binary_path.string() + "\"";
        return false;
    }
    std::vector<ElfW(Shdr)> shdrs;
    if (!ReadElfSegments(in, file_size, ehdr, out) ||
        !ReadElfSectionHeaders(in, file_size, ehdr, shdrs))
    {
        error_out = "truncated ELF tables in \"" + binary_path.string() + "\"";
        return false;
    }
    out.build_id = ReadElfBuildIdFromSections(in, file_size, shdrs);
    if (load_symbols && !ReadElfFuncSymbols(in, file_size, shdrs, out))
    {
        error_out = "no function symbol table in \"" + binary_path.string() + "\"";
        return false;
    }
    return true;
}

std::string DemangleCppSymbol(const char* raw_name)
{
    if (raw_name == nullptr || raw_name[0] == '\0')
    {
        return {};
    }
    if (!std::string_view(raw_name).starts_with("_Z"))
    {
        return {raw_name};
    }
    int status = 0;
    char* demangled = abi::__cxa_demangle(raw_name, nullptr, nullptr, &status);
    if (status == 0 && demangled != nullptr)
    {
        std::string out(demangled);
        std::free(demangled);
        return out;
    }
    std::free(demangled);
    return {raw_name};
}

bool AddressInExecRanges(std::span<const ElfExecRange> ranges, std::uintptr_t addr) noexcept
{
    if (ranges.empty())
    {
        return true;
    }
    return std::ranges::any_of(ranges, [addr](const ElfExecRange& r)
                               { return addr >= r.begin && addr < r.end; });
}

SymbolizedFrame LookupElfFrame(const ElfImageData& elf, std::uintptr_t runtime_addr,
                               std::uintptr_t load_bias)
{
    SymbolizedFrame frame{};
    frame.address = runtime_addr;
    if (runtime_addr < load_bias)
    {
        return frame;
    }
    const std::uintptr_t elf_addr = runtime_addr - load_bias;
    if (!AddressInExecRanges(elf.exec_ranges, elf_addr))
    {
        return frame;
    }
    const auto it = std::ranges::upper_bound(elf.funcs, elf_addr, {}, &ElfFuncSymbol::addr);
    if (it == elf.funcs.begin())
    {
        return frame;
    }
    const ElfFuncSymbol& sym = *(it - 1);
    const std::uintptr_t diff = elf_addr - sym.addr;
    const bool in_bounds = (sym.size > 0U) ? (diff < sym.size) : (diff < kMaxZeroSizeFuncSpan);
    if (!in_bounds)
    {
        return frame;
    }
    frame.symbol = DemangleCppSymbol(elf.strtab.c_str() + sym.name_off);
    frame.offset = diff;
    frame.resolved = !frame.symbol.empty();
    return frame;
}

std::uintptr_t ComputeLoadBias(const ElfImageData& elf, std::uintptr_t module_base) noexcept
{
    if (module_base == 0U || !elf.has_load_vaddr || module_base < elf.min_load_vaddr)
    {
        return 0U;
    }
    return module_base - elf.min_load_vaddr;
}
#endif

ProcessImageRange ComputeMainExecutableImageRange() noexcept
{
#if CORE_PLATFORM_LINUX
    MainModuleSearch search{};
    dl_iterate_phdr(&FindMainModuleCallback, &search);
    if (search.found && search.module_base < search.module_end)
    {
        return {.begin = search.module_base, .end = search.module_end};
    }
#elif CORE_PLATFORM_WINDOWS
    MODULEINFO mod{};
    if (const HMODULE exe = GetModuleHandleW(nullptr);
        exe != nullptr && GetModuleInformation(GetCurrentProcess(), exe, &mod, sizeof(mod)) != 0)
    {
        const auto base = reinterpret_cast<std::uintptr_t>(mod.lpBaseOfDll);
        return {.begin = base, .end = base + static_cast<std::uintptr_t>(mod.SizeOfImage)};
    }
#elif CORE_PLATFORM_MACOS
    const auto* header = reinterpret_cast<const mach_header_64*>(_dyld_get_image_header(0U));
    if (header != nullptr && header->magic == MH_MAGIC_64)
    {
        const auto slide = static_cast<std::uintptr_t>(_dyld_get_image_vmaddr_slide(0U));
        const auto* cmd = reinterpret_cast<const load_command*>(header + 1);
        std::uintptr_t min_addr = std::numeric_limits<std::uintptr_t>::max();
        std::uintptr_t max_addr = 0U;
        for (std::uint32_t i = 0U; i < header->ncmds; ++i)
        {
            if (cmd->cmd == LC_SEGMENT_64)
            {
                const auto* seg = reinterpret_cast<const segment_command_64*>(cmd);
                if (seg->vmsize > 0U && std::string_view(seg->segname) != "__PAGEZERO")
                {
                    const auto seg_begin = slide + static_cast<std::uintptr_t>(seg->vmaddr);
                    const auto seg_end = seg_begin + static_cast<std::uintptr_t>(seg->vmsize);
                    min_addr = std::min(min_addr, seg_begin);
                    max_addr = std::max(max_addr, seg_end);
                }
            }
            cmd = reinterpret_cast<const load_command*>(reinterpret_cast<const std::uint8_t*>(cmd) +
                                                        cmd->cmdsize);
        }
        if (min_addr < max_addr)
        {
            return {.begin = min_addr, .end = max_addr};
        }
    }
#endif
    return {};
}

} // namespace

ProcessImageRange MainExecutableImageRange() noexcept
{
    static const ProcessImageRange s_range = ComputeMainExecutableImageRange();
    return s_range;
}

ProcessBinaryInfo ReadProcessBinaryInfo()
{
#if CORE_PLATFORM_LINUX
    ProcessBinaryInfo info{};
    info.supported = true;
    info.executable_path = ReadProcSelfExePath();
    MainModuleSearch search{};
    dl_iterate_phdr(&FindMainModuleCallback, &search);
    if (search.found)
    {
        info.module_base = search.module_base;
    }
    if (!info.executable_path.empty())
    {
        ElfImageData elf{};
        std::string err;
        if (LoadElfImage(info.executable_path, false, elf, err))
        {
            info.build_id = std::move(elf.build_id);
        }
    }
    info.status = "ok";
    return info;
#else
    ProcessBinaryInfo info;
    info.status = "not supported yet";
    return info;
#endif
}

SymbolizeResult SymbolizeAddressesPlatform(const std::filesystem::path& binary_path,
                                           std::string_view expected_build_id,
                                           std::uintptr_t module_base,
                                           std::span<const std::uintptr_t> addresses)
{
#if CORE_PLATFORM_LINUX
    SymbolizeResult result{};
    result.supported = true;
    ElfImageData elf{};
    std::string err;
    if (!LoadElfImage(binary_path, true, elf, err))
    {
        result.status = std::move(err);
        return result;
    }
    if (!expected_build_id.empty() && !elf.build_id.empty() && elf.build_id != expected_build_id)
    {
        result.status = "build-id mismatch: bundle has " + std::string(expected_build_id) +
                        " but binary has " + elf.build_id;
        return result;
    }
    if (!expected_build_id.empty() && elf.build_id.empty())
    {
        result.status =
            "binary has no GNU build-id to verify against " + std::string(expected_build_id);
        return result;
    }
    const std::uintptr_t load_bias = ComputeLoadBias(elf, module_base);
    result.frames.reserve(addresses.size());
    for (const std::uintptr_t addr : addresses)
    {
        result.frames.push_back(LookupElfFrame(elf, addr, load_bias));
    }
    result.ok = true;
    result.status = "ok";
    return result;
#else
    (void)binary_path;
    (void)expected_build_id;
    (void)module_base;
    (void)addresses;
    SymbolizeResult result;
    result.status = "not supported yet";
    return result;
#endif
}

namespace
{
#if CORE_PLATFORM_WINDOWS
bool MapReadOnlyImpl(const std::filesystem::path& file_path, MappedFileView& out,
                     bool sequential) noexcept
{
    const DWORD flags =
        FILE_ATTRIBUTE_NORMAL | (sequential ? FILE_FLAG_SEQUENTIAL_SCAN : FILE_FLAG_RANDOM_ACCESS);
    HANDLE file = CreateFileW(file_path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                              OPEN_EXISTING, flags, nullptr);
    if (file == INVALID_HANDLE_VALUE)
    {
        return false;
    }
    LARGE_INTEGER file_size{};
    if (GetFileSizeEx(file, &file_size) == 0 || file_size.QuadPart <= 0)
    {
        CloseHandle(file);
        return false;
    }
    HANDLE mapping = CreateFileMappingW(file, nullptr, PAGE_READONLY, 0, 0, nullptr);
    CloseHandle(file);
    if (mapping == nullptr)
    {
        return false;
    }
    const void* base = MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0);
    if (base == nullptr)
    {
        CloseHandle(mapping);
        return false;
    }
    out.data = static_cast<const std::uint8_t*>(base);
    out.size = static_cast<std::size_t>(file_size.QuadPart);
    out.os_handle = mapping;
    return true;
}
#else
bool MapReadOnlyImpl(const std::filesystem::path& file_path, MappedFileView& out,
                     bool sequential) noexcept
{
    const int fd = ::open(file_path.c_str(), O_RDONLY);
    if (fd < 0)
    {
        return false;
    }
    struct stat st{};
    if (::fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0)
    {
        ::close(fd);
        return false;
    }
    const auto size = static_cast<std::size_t>(st.st_size);
    void* base = ::mmap(nullptr, size, PROT_READ, MAP_PRIVATE, fd, 0);
    ::close(fd);
    if (base == MAP_FAILED)
    {
        return false;
    }
    (void)::madvise(base, size, sequential ? MADV_SEQUENTIAL : MADV_RANDOM);
    out.data = static_cast<const std::uint8_t*>(base);
    out.size = size;
    return true;
}
#endif
}

bool MapReadOnlyFilePlatform(const std::filesystem::path& file_path, MappedFileView& out,
                             bool sequential) noexcept
{
    out = {};
    return MapReadOnlyImpl(file_path, out, sequential);
}

void UnmapReadOnlyFilePlatform(MappedFileView& view) noexcept
{
    if (view.data != nullptr)
    {
#if CORE_PLATFORM_WINDOWS
        UnmapViewOfFile(view.data);
        if (view.os_handle != nullptr)
        {
            CloseHandle(static_cast<HANDLE>(view.os_handle));
        }
#else
        ::munmap(const_cast<std::uint8_t*>(view.data), view.size);
#endif
    }
    view = {};
}

const char* GetEnv(const char* name) noexcept
{
    return name != nullptr ? std::getenv(name) : nullptr;
}

}
