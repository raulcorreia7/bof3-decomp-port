#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#if defined(_WIN32)
#define CORE_PLATFORM_WINDOWS 1
#else
#define CORE_PLATFORM_WINDOWS 0
#endif

#if defined(__linux__)
#define CORE_PLATFORM_LINUX 1
#else
#define CORE_PLATFORM_LINUX 0
#endif

#if defined(__APPLE__) && defined(__MACH__)
#define CORE_PLATFORM_MACOS 1
#else
#define CORE_PLATFORM_MACOS 0
#endif

#if defined(__x86_64__) || defined(_M_X64)
#define CORE_ARCH_X64 1
#else
#define CORE_ARCH_X64 0
#endif

#if defined(__i386__) || defined(_M_IX86)
#define CORE_ARCH_X86 1
#else
#define CORE_ARCH_X86 0
#endif

#if defined(__aarch64__) || defined(_M_ARM64)
#define CORE_ARCH_ARM64 1
#else
#define CORE_ARCH_ARM64 0
#endif

#if UINTPTR_MAX == 0xFFFFFFFFu
#define CORE_PTR32 1
#else
#define CORE_PTR32 0
#endif

#if defined(__clang__)
#define CORE_COMPILER_CLANG 1
#else
#define CORE_COMPILER_CLANG 0
#endif

#if defined(__GNUC__) && !defined(__clang__)
#define CORE_COMPILER_GCC 1
#else
#define CORE_COMPILER_GCC 0
#endif

#if defined(_MSC_VER) && !defined(__clang__)
#define CORE_COMPILER_MSVC 1
#else
#define CORE_COMPILER_MSVC 0
#endif

#if defined(CORE_SHARED)
#if CORE_PLATFORM_WINDOWS
#if defined(CORE_EXPORTS)
#define CORE_API __declspec(dllexport)
#else
#define CORE_API __declspec(dllimport)
#endif
#else
#define CORE_API __attribute__((visibility("default")))
#endif
#else
#define CORE_API
#endif

#if CORE_COMPILER_MSVC
#define CORE_FORCEINLINE __forceinline
#define CORE_NOINLINE __declspec(noinline)
#define CORE_UNREACHABLE() __assume(0)
#elif CORE_COMPILER_GCC || CORE_COMPILER_CLANG
#define CORE_FORCEINLINE inline __attribute__((always_inline))
#define CORE_NOINLINE __attribute__((noinline))
#define CORE_UNREACHABLE() __builtin_unreachable()
#else
#define CORE_FORCEINLINE inline
#define CORE_NOINLINE
#define CORE_UNREACHABLE() ((void)0)
#endif

#define CORE_ALIGN_N(n) alignas(n)

namespace core
{

using CrashHandlerFn = void (*)(const char* reason, std::span<const std::uintptr_t> stack);

bool IsStderrTty();

void RecordObservedThread();

std::span<const std::uintptr_t> SampleObservedThreadStack();

std::size_t CaptureCurrentStack(std::span<std::uintptr_t> out) noexcept;

void InstallCrashHandlers(CrashHandlerFn handler);

void UninstallCrashHandlers();

bool MakeDirectoryRaw(const char* path) noexcept;

int OpenWriteFileRaw(const char* path) noexcept;

void WriteBytesRaw(int fd, std::span<const char> data) noexcept;

void WriteTextRaw(int fd, std::string_view text) noexcept;

void WriteStderrRaw(std::string_view text) noexcept;

void CloseFileRaw(int fd) noexcept;

void WriteStackTraceRaw(int fd, std::span<const std::uintptr_t> stack) noexcept;

void SetHighResolutionTimerSlack() noexcept;

std::FILE* OpenFilePlatform(const std::filesystem::path& file_path, const char* mode);

bool SeekFilePlatform(std::FILE* file, std::int64_t offset) noexcept;

bool ReplaceFileAtomicPlatform(const std::filesystem::path& from, const std::filesystem::path& to,
                               std::string* error_out);

struct RawProcessCounters
{
    std::uint64_t rss_bytes = 0U;
    double cpu_time_sec = 0.0;
};

RawProcessCounters ReadProcessCountersPlatform() noexcept;

bool LocalTimePlatform(std::time_t seconds, std::tm& out) noexcept;

[[nodiscard]] std::int64_t WallClockSecondsPlatform() noexcept;

struct ProcessBinaryInfo
{
    bool supported = false;
    std::uintptr_t module_base = 0U;
    std::string build_id;
    std::string executable_path;
    std::string status;
};

struct ProcessImageRange
{
    std::uintptr_t begin = 0U;
    std::uintptr_t end = 0U;
};

[[nodiscard]] ProcessImageRange MainExecutableImageRange() noexcept;

struct SymbolizedFrame
{
    std::uintptr_t address = 0U;
    std::string symbol;
    std::uintptr_t offset = 0U;
    bool resolved = false;
};

struct SymbolizeResult
{
    bool supported = false;
    bool ok = false;
    std::string status;
    std::vector<SymbolizedFrame> frames;
};

[[nodiscard]] ProcessBinaryInfo ReadProcessBinaryInfo();

[[nodiscard]] SymbolizeResult SymbolizeAddressesPlatform(const std::filesystem::path& binary_path,
                                                         std::string_view expected_build_id,
                                                         std::uintptr_t module_base,
                                                         std::span<const std::uintptr_t> addresses);

struct MappedFileView
{
    const std::uint8_t* data = nullptr;
    std::size_t size = 0U;
    void* os_handle = nullptr;
};

[[nodiscard]] bool MapReadOnlyFilePlatform(const std::filesystem::path& file_path,
                                           MappedFileView& out, bool sequential = false) noexcept;

void UnmapReadOnlyFilePlatform(MappedFileView& view) noexcept;

[[nodiscard]] const char* GetEnv(const char* name) noexcept;

}
