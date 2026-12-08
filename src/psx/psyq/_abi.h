/* SPDX-License-Identifier: MIT */
#ifndef BOF3_COMPAT_PSYQ_ABI_H
#define BOF3_COMPAT_PSYQ_ABI_H

#include <stddef.h>
#include <stdint.h>

#if defined(__cplusplus)
#define BOF3_PSYQ_ASSERT_SIZE(name, type, expected)                                                \
    static_assert(sizeof(type) == (expected), #name " must match PS1 ABI size")
#define BOF3_PSYQ_EXTERN_C_BEGIN                                                                   \
    extern "C"                                                                                     \
    {
#define BOF3_PSYQ_EXTERN_C_END }
#elif defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
#define BOF3_PSYQ_ASSERT_SIZE(name, type, expected)                                                \
    _Static_assert(sizeof(type) == (expected), #name " must match PS1 ABI size")
#define BOF3_PSYQ_EXTERN_C_BEGIN
#define BOF3_PSYQ_EXTERN_C_END
#else
#define BOF3_PSYQ_ASSERT_JOIN2(a, b) a##b
#define BOF3_PSYQ_ASSERT_JOIN(a, b) BOF3_PSYQ_ASSERT_JOIN2(a, b)
#define BOF3_PSYQ_ASSERT_SIZE(name, type, expected)                                                \
    typedef char BOF3_PSYQ_ASSERT_JOIN(bof3_psyq_size_, name)[(sizeof(type) == (expected)) ? 1 : -1]
#define BOF3_PSYQ_EXTERN_C_BEGIN
#define BOF3_PSYQ_EXTERN_C_END
#endif

#endif
