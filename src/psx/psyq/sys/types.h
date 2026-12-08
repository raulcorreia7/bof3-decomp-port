/* SPDX-License-Identifier: MIT */
#ifndef BOF3_COMPAT_PSYQ_SYS_TYPES_H
#define BOF3_COMPAT_PSYQ_SYS_TYPES_H

#include <stddef.h>
#include <stdint.h>

#ifndef _UCHAR_T
#define _UCHAR_T
typedef uint8_t u_char;
#endif

#ifndef _USHORT_T
#define _USHORT_T
typedef uint16_t u_short;
#endif

#ifndef _UINT_T
#define _UINT_T
typedef uint32_t u_int;
#endif

#ifndef _ULONG_T
#define _ULONG_T
typedef uint32_t u_long;
#endif

typedef uint8_t unchar;
typedef uint16_t ushort;
typedef uint32_t uint;
typedef uint32_t ulong;
typedef uint32_t sys_clock;

typedef struct _quad
{
    int32_t val[2];
} quad;

#endif
