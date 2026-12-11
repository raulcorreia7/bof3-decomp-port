/* SPDX-License-Identifier: MIT */
#ifndef CORE_MEMORY_H
#define CORE_MEMORY_H

#ifdef __cplusplus
#include <cstddef>

namespace core
{
int AbsInt(int x);
void* MemoryCopy(void* dst, const void* src, std::size_t n);
void* MemoryMove(void* dst, const void* src, std::size_t n);
void* MemorySet(void* dst, int c, std::size_t n);
std::size_t StringLength(const char* s);
char* StringCopy(char* dst, const char* src);
char* StringCopyN(char* dst, const char* src, std::size_t n);
char* StringAppend(char* dst, const char* src);
int StringCompare(const char* a, const char* b);
int StringCompareN(const char* a, const char* b, std::size_t n);
} // namespace core

extern "C"
{
    void* CoreMemoryCopy(void* dst, const void* src, std::size_t n);
    void* CoreMemoryMove(void* dst, const void* src, std::size_t n);
    void* CoreMemorySet(void* dst, int c, std::size_t n);
#if defined(__GNUC__) || defined(__clang__)
    int CoreWriteFormatted(char* dst, const char* fmt, ...)
        __attribute__((__format__(__printf__, 2, 3)));
#else
    int CoreWriteFormatted(char* dst, const char* fmt, ...);
#endif
}
#else
#include <stddef.h>

void* CoreMemoryCopy(void* dst, const void* src, size_t n);
void* CoreMemoryMove(void* dst, const void* src, size_t n);
void* CoreMemorySet(void* dst, int c, size_t n);
int CoreWriteFormatted(char* dst, const char* fmt, ...);
#endif

#endif
