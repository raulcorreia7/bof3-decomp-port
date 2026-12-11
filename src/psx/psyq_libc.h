/* SPDX-License-Identifier: MIT */
#ifndef PSX_PSYQ_LIBC_H
#define PSX_PSYQ_LIBC_H

#include <stddef.h>

#if defined(__cplusplus)
extern "C"
{
#endif

    int PsxLibc_Abs(int x);
    void* PsxLibc_Memcpy(void* dst, const void* src, size_t n);
    void* PsxLibc_Memmove(void* dst, const void* src, size_t n);
    void* PsxLibc_Memset(void* dst, int c, size_t n);
    size_t PsxLibc_StrLen(const char* s);
    char* PsxLibc_StrCpy(char* dst, const char* src);
    char* PsxLibc_StrNCpy(char* dst, const char* src, size_t n);
    char* PsxLibc_StrCat(char* dst, const char* src);
    int PsxLibc_StrCmp(const char* a, const char* b);
    int PsxLibc_StrNCmp(const char* a, const char* b, size_t n);
#if defined(__GNUC__) || defined(__clang__)
    int PsxLibc_Sprintf(char* dst, const char* fmt, ...)
        __attribute__((__format__(__printf__, 2, 3)));
#else
int PsxLibc_Sprintf(char* dst, const char* fmt, ...);
#endif

#if defined(__cplusplus)
}
#endif

#endif
