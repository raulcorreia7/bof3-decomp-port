/* SPDX-License-Identifier: MIT */
#ifndef PSYQ_STRING_H
#define PSYQ_STRING_H

#if defined(_MSC_VER) && !defined(__clang__)
#include <../ucrt/string.h>
#else
#include_next <string.h>
#endif

#endif
