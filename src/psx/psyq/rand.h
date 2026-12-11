/* SPDX-License-Identifier: MIT */
#ifndef PSYQ_RAND_H
#define PSYQ_RAND_H

#include "_abi.h"

#include <stdlib.h>

#ifndef RAND_MAX
#define RAND_MAX 32767
#endif

PSYQ_EXTERN_C_BEGIN

int PsxBackend_Rand(void);
void PsxBackend_Srand(unsigned int seed);

PSYQ_EXTERN_C_END

#if !defined(__cplusplus)
#undef rand
#undef srand
#define rand PsxBackend_Rand
#define srand PsxBackend_Srand
#endif

#endif
