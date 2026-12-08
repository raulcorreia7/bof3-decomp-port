/* SPDX-License-Identifier: MIT */
#ifndef BOF3_COMPAT_PSYQ_LIBETC_H
#define BOF3_COMPAT_PSYQ_LIBETC_H

#include "_abi.h"

#include <stdint.h>

#define MODE_NTSC 0
#define MODE_PAL 1

#define PADL2 (1u << 0)
#define PADR2 (1u << 1)
#define PADL1 (1u << 2)
#define PADR1 (1u << 3)
#define PADRup (1u << 4)
#define PADRright (1u << 5)
#define PADRdown (1u << 6)
#define PADRleft (1u << 7)
#define PADselect (1u << 8)
#define PADstart (1u << 11)
#define PADLup (1u << 12)
#define PADLright (1u << 13)
#define PADLdown (1u << 14)
#define PADLleft (1u << 15)

BOF3_PSYQ_EXTERN_C_BEGIN

int ResetCallback(void);
int StopCallback(void);
int RestartCallback(void);
int CheckCallback(void);

int VSync(int mode);
int VSyncCallback(void (*func)(void));

int32_t GetVideoMode(void);
int32_t SetVideoMode(int32_t mode);

void PadInit(int mode);
uint32_t PadRead(int id);
void PadStop(void);

BOF3_PSYQ_EXTERN_C_END

#endif
