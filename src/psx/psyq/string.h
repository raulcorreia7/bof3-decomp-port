/* SPDX-License-Identifier: MIT */
#ifndef BOF3_COMPAT_PSYQ_STRING_H
#define BOF3_COMPAT_PSYQ_STRING_H

#if defined(_MSC_VER) && !defined(__clang__)
#include <../ucrt/string.h>
#else
#include_next <string.h>
#endif

#endif
