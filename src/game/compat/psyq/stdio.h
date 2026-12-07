/* SPDX-License-Identifier: MIT */
#ifndef BOF3_COMPAT_PSYQ_STDIO_H
#define BOF3_COMPAT_PSYQ_STDIO_H

#if defined(_MSC_VER) && !defined(__clang__)
#include <../ucrt/stdio.h>
#else
#include_next <stdio.h>
#endif

#endif
