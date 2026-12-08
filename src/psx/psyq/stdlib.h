/* SPDX-License-Identifier: MIT */
#ifndef BOF3_COMPAT_PSYQ_STDLIB_H
#define BOF3_COMPAT_PSYQ_STDLIB_H

#if defined(_MSC_VER) && !defined(__clang__)
#include <../ucrt/stdlib.h>
#else
#include_next <stdlib.h>
#endif

#endif
