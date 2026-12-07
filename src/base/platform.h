#pragma once

#include <cstdint>
#include <span>

#if defined(_WIN32)
#define PLATFORM_WINDOWS 1
#else
#define PLATFORM_WINDOWS 0
#endif

#if defined(__linux__)
#define PLATFORM_LINUX 1
#else
#define PLATFORM_LINUX 0
#endif

#if defined(__APPLE__) && defined(__MACH__)
#define PLATFORM_MACOS 1
#else
#define PLATFORM_MACOS 0
#endif

#if defined(__x86_64__) || defined(_M_X64)
#define ARCH_X64 1
#else
#define ARCH_X64 0
#endif

#if defined(__i386__) || defined(_M_IX86)
#define ARCH_X86 1
#else
#define ARCH_X86 0
#endif

#if defined(__aarch64__) || defined(_M_ARM64)
#define ARCH_ARM64 1
#else
#define ARCH_ARM64 0
#endif

#if UINTPTR_MAX == 0xFFFFFFFFu
#define BOF3_PTR32 1
#else
#define BOF3_PTR32 0
#endif

#if defined(__clang__)
#define COMPILER_CLANG 1
#else
#define COMPILER_CLANG 0
#endif

#if defined(__GNUC__) && !defined(__clang__)
#define COMPILER_GCC 1
#else
#define COMPILER_GCC 0
#endif

#if defined(_MSC_VER) && !defined(__clang__)
#define COMPILER_MSVC 1
#else
#define COMPILER_MSVC 0
#endif

#if defined(BOF3_GAME_SHARED)
#if PLATFORM_WINDOWS
#if defined(BOF3_GAME_EXPORTS)
#define BOF3_API __declspec(dllexport)
#else
#define BOF3_API __declspec(dllimport)
#endif
#else
#define BOF3_API __attribute__((visibility("default")))
#endif
#else
#define BOF3_API
#endif

#if COMPILER_MSVC
#define FORCEINLINE __forceinline
#define NOINLINE __declspec(noinline)
#define BOF3_UNREACHABLE() __assume(0)
#elif COMPILER_GCC || COMPILER_CLANG
#define FORCEINLINE inline __attribute__((always_inline))
#define NOINLINE __attribute__((noinline))
#define BOF3_UNREACHABLE() __builtin_unreachable()
#else
#define FORCEINLINE inline
#define NOINLINE
#define BOF3_UNREACHABLE() ((void)0)
#endif

#define ALIGN_N(n) alignas(n)

namespace bof3
{

bool IsStderrTty();

void RecordObservedThread();

std::span<const std::uintptr_t> SampleObservedThreadStack();

}
