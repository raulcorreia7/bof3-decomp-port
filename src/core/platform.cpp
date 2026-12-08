#include "core/platform.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#if CORE_PLATFORM_LINUX
#include <chrono>
#include <csignal> // IWYU pragma: keep
#include <execinfo.h>
#include <fcntl.h>
#include <pthread.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/uio.h>
#include <thread>
#include <ucontext.h> // IWYU pragma: keep
#include <unistd.h>
#elif CORE_PLATFORM_MACOS
#include <csignal> // IWYU pragma: keep
#include <execinfo.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#elif CORE_PLATFORM_WINDOWS
#include <direct.h>
#include <fcntl.h>
#include <io.h>
#include <sys/stat.h>
#include <windows.h>
#else
#include <fcntl.h>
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
constexpr std::size_t kHexFramingChars = 3U; // "0x" + '\n'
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

std::uintptr_t ContextSp(void* context) noexcept
{
#if CORE_PLATFORM_LINUX && CORE_ARCH_X64
    if (context != nullptr)
    {
        const auto& regs = static_cast<ucontext_t*>(context)->uc_mcontext.gregs;
        return static_cast<std::uintptr_t>(regs[REG_RSP]);
    }
#elif CORE_PLATFORM_LINUX && CORE_ARCH_X86
    if (context != nullptr)
    {
        const auto& regs = static_cast<ucontext_t*>(context)->uc_mcontext.gregs;
        return static_cast<std::uintptr_t>(regs[REG_ESP]);
    }
#else
    (void)context;
#endif
    return 0U;
}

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

} // namespace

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
    // Warm up libgcc unwinder before a signal arrives.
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
#if CORE_PLATFORM_LINUX || CORE_PLATFORM_MACOS
    WriteTextRaw(fd, "\nSymbols:\n");
    std::array<void*, kMaxStack> raw{};
    const std::size_t count = std::min(stack.size(), raw.size());
    for (std::size_t i = 0; i < count; ++i)
    {
        raw[i] = reinterpret_cast<void*>(stack[i]);
    }
    backtrace_symbols_fd(raw.data(), static_cast<int>(count), fd);
#endif
}

} // namespace core
