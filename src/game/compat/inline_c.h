/* See docs/architecture.md, "SDK headers". */
#ifndef BOF3_COMPAT_INLINE_C_H
#define BOF3_COMPAT_INLINE_C_H

#include_next <inline_c.h>

#ifdef __cplusplus
extern "C" {
#endif
void Psyz_GteDataWrite(unsigned reg, unsigned int value);
unsigned int Psyz_GteDataRead(unsigned reg);
void Psyz_GteCommand(unsigned int cmd);
#ifdef __cplusplus
}
#endif

#define BOF3_GTE_WORD(p, i) (((const unsigned int*)(p))[i])

#undef gte_ldv0
#define gte_ldv0(r0) \
    (Psyz_GteDataWrite(0, BOF3_GTE_WORD(r0, 0)), Psyz_GteDataWrite(1, BOF3_GTE_WORD(r0, 1)))
#undef gte_ldv3c
#define gte_ldv3c(r0)                                                                        \
    (Psyz_GteDataWrite(0, BOF3_GTE_WORD(r0, 0)), Psyz_GteDataWrite(1, BOF3_GTE_WORD(r0, 1)), \
     Psyz_GteDataWrite(2, BOF3_GTE_WORD(r0, 2)), Psyz_GteDataWrite(3, BOF3_GTE_WORD(r0, 3)), \
     Psyz_GteDataWrite(4, BOF3_GTE_WORD(r0, 4)), Psyz_GteDataWrite(5, BOF3_GTE_WORD(r0, 5)))
#undef gte_rtps
#define gte_rtps() Psyz_GteCommand(0x0180001)
#undef gte_rtpt
#define gte_rtpt() Psyz_GteCommand(0x0280030)
#undef gte_stsxy
#define gte_stsxy(r0) (*(unsigned int*)(r0) = Psyz_GteDataRead(14))
#undef gte_stsxy2
#define gte_stsxy2(r0) (*(unsigned int*)(r0) = Psyz_GteDataRead(14))
#undef gte_stsxy3
#define gte_stsxy3(r0, r1, r2)                                                                 \
    (*(unsigned int*)(r0) = Psyz_GteDataRead(12), *(unsigned int*)(r1) = Psyz_GteDataRead(13), \
     *(unsigned int*)(r2) = Psyz_GteDataRead(14))
#undef gte_stszotz
#define gte_stszotz(r0) (*(int*)(r0) = (int)Psyz_GteDataRead(19) >> 2)

#endif
