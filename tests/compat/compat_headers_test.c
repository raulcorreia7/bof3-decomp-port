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
A_SZ(DR_ENV, PSYQ_OT_SIZE(68));
A_SZ(DRAWENV, PSYQ_OT_SIZE(PSYQ_OT_SIZE(28) + PSYQ_OT_SIZE(68)));
A_OFF(DRAWENV, dr_env, PSYQ_OT_SIZE(28));
A_SZ(DISPENV, 20);
A_OFF(DISPENV, isinter, 16);
A_SZ(P_TAG, PSYQ_OT_SIZE(12));
A_OFF(P_TAG, code, 11);
A_SZ(POLY_F3, PSYQ_OT_SIZE(24));
A_SZ(POLY_F4, PSYQ_OT_SIZE(28));
A_SZ(POLY_FT3, PSYQ_OT_SIZE(36));
A_SZ(POLY_FT4, PSYQ_OT_SIZE(44));
A_OFF(POLY_FT4, tpage, 26);
A_SZ(POLY_G3, PSYQ_OT_SIZE(32));
A_SZ(POLY_G4, PSYQ_OT_SIZE(40));
A_SZ(POLY_GT3, PSYQ_OT_SIZE(44));
A_SZ(POLY_GT4, PSYQ_OT_SIZE(56));
A_OFF(POLY_GT4, r3, 44);
A_SZ(LINE_F2, PSYQ_OT_SIZE(20));
A_SZ(LINE_G2, PSYQ_OT_SIZE(24));
A_SZ(LINE_F3, PSYQ_OT_SIZE(28));
A_SZ(LINE_G3, PSYQ_OT_SIZE(36));
A_SZ(LINE_F4, PSYQ_OT_SIZE(32));
A_SZ(LINE_G4, PSYQ_OT_SIZE(44));
A_SZ(SPRT, PSYQ_OT_SIZE(24));
A_SZ(SPRT_16, PSYQ_OT_SIZE(20));
A_SZ(SPRT_8, PSYQ_OT_SIZE(20));
A_SZ(TILE, PSYQ_OT_SIZE(20));
A_SZ(TILE_16, PSYQ_OT_SIZE(16));
A_SZ(TILE_8, PSYQ_OT_SIZE(16));
A_SZ(TILE_1, PSYQ_OT_SIZE(16));
A_SZ(DR_MODE, PSYQ_OT_SIZE(16));
A_SZ(DR_TWIN, PSYQ_OT_SIZE(16));
A_SZ(DR_AREA, PSYQ_OT_SIZE(16));
A_SZ(DR_OFFSET, PSYQ_OT_SIZE(16));
A_SZ(DR_MOVE, PSYQ_OT_SIZE(28));
A_SZ(DR_LOAD, PSYQ_OT_SIZE(72));
A_SZ(DR_TPAGE, PSYQ_OT_SIZE(12));
A_SZ(DR_STP, PSYQ_OT_SIZE(16));
A_SZ(DR_MASK, PSYQ_OT_SIZE(16));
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

int RunCompatHeadersCTest(void) {
    POLY_FT4 p;
    uint64_t tag = 0;
    memset(&p, 0, sizeof(p));
    setPolyFT4(&p);
    setaddr(&p, 0x123456u);
    memcpy(&tag, &p.tag, sizeof(tag));
    return (tag == 0x0900000000123456ULL && getcode(&p) == 0x2cu && ABS(-7) == 7) ? 0 : 1;
}
