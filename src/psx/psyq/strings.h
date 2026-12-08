/* SPDX-License-Identifier: MIT */
#ifndef PSYQ_STRINGS_H
#define PSYQ_STRINGS_H

#include "_abi.h"

#include <stddef.h>
#include <string.h>

#if defined(__has_include_next)
#if __has_include_next(<strings.h>)
#include_next <strings.h>
#endif
#elif !defined(_MSC_VER)
#include_next <strings.h>
#endif

#if defined(_MSC_VER)
PSYQ_EXTERN_C_BEGIN
char* index(const char* s, int c);
char* rindex(const char* s, int c);
void bcopy(const void* src, void* dst, size_t n);
void bzero(void* dst, size_t n);
int bcmp(const void* a, const void* b, size_t n);
PSYQ_EXTERN_C_END
#endif

#endif
