/* SPDX-License-Identifier: MIT */
#ifndef BOF3_COMPAT_PSYQ_MEMORY_H
#define BOF3_COMPAT_PSYQ_MEMORY_H

#include "_abi.h"

#include <stddef.h>
#include <string.h>

#if defined(__has_include)
#if __has_include(<strings.h>) && !defined(_MSC_VER)
#include <strings.h>
#endif
#endif

#if defined(_MSC_VER)
BOF3_PSYQ_EXTERN_C_BEGIN
void bcopy(const void* src, void* dst, size_t n);
void bzero(void* dst, size_t n);
int bcmp(const void* a, const void* b, size_t n);
BOF3_PSYQ_EXTERN_C_END
#endif

#endif
