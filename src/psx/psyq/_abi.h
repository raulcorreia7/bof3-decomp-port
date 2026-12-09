/* SPDX-License-Identifier: MIT */
#ifndef PSYQ_ABI_H
#define PSYQ_ABI_H

#include "_backend.h"

#include <stddef.h>
#include <stdint.h>

typedef long psx_long_t;
typedef unsigned long psx_ulong_t;
typedef uintptr_t psyq_ulong_t;

#if defined(__cplusplus)
#define PSYQ_ASSERT_SIZE(name, type, expected)                                                     \
    static_assert(sizeof(type) == (expected), #name " must match PS1 ABI size")
#define PSYQ_EXTERN_C_BEGIN                                                                        \
    extern "C"                                                                                     \
    {
#define PSYQ_EXTERN_C_END }
#elif defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
#define PSYQ_ASSERT_SIZE(name, type, expected)                                                     \
    _Static_assert(sizeof(type) == (expected), #name " must match PS1 ABI size")
#define PSYQ_EXTERN_C_BEGIN
#define PSYQ_EXTERN_C_END
#else
#define PSYQ_ASSERT_JOIN2(a, b) a##b
#define PSYQ_ASSERT_JOIN(a, b) PSYQ_ASSERT_JOIN2(a, b)
#define PSYQ_ASSERT_SIZE(name, type, expected)                                                     \
    typedef char PSYQ_ASSERT_JOIN(bof3_psyq_size_, name)[(sizeof(type) == (expected)) ? 1 : -1]
#define PSYQ_EXTERN_C_BEGIN
#define PSYQ_EXTERN_C_END
#endif

#endif
