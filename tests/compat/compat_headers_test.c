/* SPDX-License-Identifier: MIT */
#include <abs.h>
#include <inline_c.h>
#include <kernel.h>
#include <libapi.h>
#include <libcard.h>
#include <libcd.h>
#include <libetc.h>
#include <libgpu.h>
#include <libgte.h>
#include <libpad.h>
#include <libpress.h>
#include <libsnd.h>
#include <libspu.h>
#include <memory.h>
#include <rand.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/types.h>

#define A_SZ(T, N) _Static_assert(sizeof(T) == (N), #T)
#define A_OFF(T, F, N) _Static_assert(offsetof(T, F) == (N), #T "." #F)

_Static_assert(sizeof(size_t) == sizeof(void*), "size_t");
_Static_assert(sizeof(wchar_t) >= 2, "wchar_t");
A_SZ(u_char, 1);
A_SZ(u_short, 2);
A_SZ(u_int, 4);
A_SZ(u_long, 4);

A_SZ(MATRIX, 32);
A_OFF(MATRIX, t, 20);
A_SZ(VECTOR, 16);
A_SZ(SVECTOR, 8);
A_SZ(CVECTOR, 4);
A_SZ(DVECTOR, 4);

A_SZ(RECT, 8);
A_SZ(DR_ENV, 64);
A_SZ(DRAWENV, 92);
A_OFF(DRAWENV, dr_env, 28);
A_SZ(DISPENV, 20);
A_OFF(DISPENV, isinter, 16);
A_SZ(P_TAG, 8);
A_OFF(P_TAG, code, 7);
A_SZ(POLY_F3, 20);
A_SZ(POLY_F4, 24);
A_SZ(POLY_FT3, 32);
A_SZ(POLY_FT4, 40);
A_OFF(POLY_FT4, tpage, 22);
A_SZ(POLY_G3, 28);
A_SZ(POLY_G4, 36);
A_SZ(POLY_GT3, 40);
A_SZ(POLY_GT4, 52);
A_OFF(POLY_GT4, r3, 40);
A_SZ(LINE_F2, 16);
A_SZ(LINE_G2, 20);
A_SZ(LINE_F3, 24);
A_SZ(LINE_G3, 32);
A_SZ(LINE_F4, 28);
A_SZ(LINE_G4, 40);
A_SZ(SPRT, 20);
A_SZ(SPRT_16, 16);
A_SZ(SPRT_8, 16);
A_SZ(TILE, 16);
A_SZ(TILE_16, 12);
A_SZ(TILE_8, 12);
A_SZ(TILE_1, 12);
A_SZ(DR_MODE, 12);
A_SZ(DR_TWIN, 12);
A_SZ(DR_AREA, 12);
A_SZ(DR_OFFSET, 12);
A_SZ(DR_MOVE, 24);
A_SZ(DR_LOAD, 68);
A_SZ(DR_TPAGE, 8);
A_SZ(DR_STP, 12);
A_SZ(DR_MASK, 12);
_Static_assert(sizeof(TIM_IMAGE) == (sizeof(void*) == 4 ? 20 : 40), "TIM_IMAGE");

A_SZ(CdlLOC, 4);
A_SZ(CdlFILTER, 4);
A_SZ(CdlFILE, 24);
A_OFF(CdlFILE, name, 8);
A_SZ(SpuVolume, 4);
A_SZ(SpuVoiceAttr, 64);
A_OFF(SpuVoiceAttr, addr, 28);
A_SZ(SpuReverbAttr, 20);
A_SZ(SpuExtAttr, 12);
A_SZ(SpuCommonAttr, 40);
A_SZ(VabHdr, 32);
A_SZ(ProgAtr, 16);
A_SZ(VagAtr, 32);
A_SZ(DECDCTENV, 256);
A_SZ(struct EXEC, 60);

int main(void) {
    POLY_FT4 p;
    uint32_t tag = 0;
    memset(&p, 0, sizeof(p));
    setPolyFT4(&p);
    setaddr(&p, 0x123456u);
    memcpy(&tag, &p.tag, sizeof(tag));
    return (tag == 0x09123456u && getcode(&p) == 0x2cu && ABS(-7) == 7) ? 0 : 1;
}
