/* SPDX-License-Identifier: MIT */
#ifndef PSYQ_INLINE_C_H
#define PSYQ_INLINE_C_H

#include "_abi.h"

#include <stdint.h>

PSYQ_EXTERN_C_BEGIN

void PsxBackend_GteDataWrite(unsigned reg, unsigned int value);
unsigned int PsxBackend_GteDataRead(unsigned reg);
void PsxBackend_GteCommand(unsigned int cmd);

PSYQ_EXTERN_C_END

#define PSYQ_GTE_WORD(p, i) (((const uint32_t*)(p))[i])

#define gte_ldv0(r0)                                                                               \
    (PsxBackend_GteDataWrite(0, PSYQ_GTE_WORD(r0, 0)),                                             \
     PsxBackend_GteDataWrite(1, PSYQ_GTE_WORD(r0, 1)))
#define gte_ldv1(r0)                                                                               \
    (PsxBackend_GteDataWrite(2, PSYQ_GTE_WORD(r0, 0)),                                             \
     PsxBackend_GteDataWrite(3, PSYQ_GTE_WORD(r0, 1)))
#define gte_ldv2(r0)                                                                               \
    (PsxBackend_GteDataWrite(4, PSYQ_GTE_WORD(r0, 0)),                                             \
     PsxBackend_GteDataWrite(5, PSYQ_GTE_WORD(r0, 1)))
#define gte_ldv3(r0, r1, r2) (gte_ldv0(r0), gte_ldv1(r1), gte_ldv2(r2))
#define gte_ldv3c(r0)                                                                              \
    (PsxBackend_GteDataWrite(0, PSYQ_GTE_WORD(r0, 0)),                                             \
     PsxBackend_GteDataWrite(1, PSYQ_GTE_WORD(r0, 1)),                                             \
     PsxBackend_GteDataWrite(2, PSYQ_GTE_WORD(r0, 2)),                                             \
     PsxBackend_GteDataWrite(3, PSYQ_GTE_WORD(r0, 3)),                                             \
     PsxBackend_GteDataWrite(4, PSYQ_GTE_WORD(r0, 4)),                                             \
     PsxBackend_GteDataWrite(5, PSYQ_GTE_WORD(r0, 5)))

#define gte_rtps() PsxBackend_GteCommand(0x0180001u)
#define gte_rtpt() PsxBackend_GteCommand(0x0280030u)
#define gte_nclip() PsxBackend_GteCommand(0x1400006u)
#define gte_avsz3() PsxBackend_GteCommand(0x158002du)
#define gte_avsz4() PsxBackend_GteCommand(0x168002eu)

#define gte_stsxy0(r0) (*(uint32_t*)(r0) = PsxBackend_GteDataRead(12))
#define gte_stsxy1(r0) (*(uint32_t*)(r0) = PsxBackend_GteDataRead(13))
#define gte_stsxy2(r0) (*(uint32_t*)(r0) = PsxBackend_GteDataRead(14))
#define gte_stsxy(r0) (*(uint32_t*)(r0) = PsxBackend_GteDataRead(14))
#define gte_stsxy3(r0, r1, r2)                                                                     \
    (*(uint32_t*)(r0) = PsxBackend_GteDataRead(12), *(uint32_t*)(r1) = PsxBackend_GteDataRead(13), \
     *(uint32_t*)(r2) = PsxBackend_GteDataRead(14))
#define gte_stsz(r0) (*(int32_t*)(r0) = (int32_t)PsxBackend_GteDataRead(19))
#define gte_stszotz(r0) (*(int32_t*)(r0) = (int32_t)PsxBackend_GteDataRead(19) >> 2)
#define gte_stopz(r0) (*(int32_t*)(r0) = (int32_t)PsxBackend_GteDataRead(24))
#define gte_stotz(r0) (*(int32_t*)(r0) = (int32_t)PsxBackend_GteDataRead(7))

#endif
