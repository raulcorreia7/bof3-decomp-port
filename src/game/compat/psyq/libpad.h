/* SPDX-License-Identifier: MIT */
#ifndef BOF3_COMPAT_PSYQ_LIBPAD_H
#define BOF3_COMPAT_PSYQ_LIBPAD_H

#include "_abi.h"

#include <stdint.h>

#define PadStateDiscon 0
#define PadStateFindPad 1
#define PadStateFindCTP1 2
#define PadStateFindCTP2 3
#define PadStateReqInfo 4
#define PadStateExecCmd 5
#define PadStateStable 6

#define InfoModeCurID 1
#define InfoModeCurExID 2
#define InfoModeCurExOffs 3
#define InfoModeIdTable 4

BOF3_PSYQ_EXTERN_C_BEGIN

void PadInitDirect(uint8_t* pad1, uint8_t* pad2);
void PadInitMtap(uint8_t* pad1, uint8_t* pad2);
void PadInitGun(uint8_t* pad1, int len);
void PadStartCom(void);
void PadStopCom(void);
int PadGetState(int port);
int PadInfoMode(int port, int term, int offs);
int PadInfoAct(int port, int actno, int term);
int PadInfoComb(int port, int listno, int offs);
int PadSetMainMode(int port, int offs, int lock);
void PadSetAct(int port, uint8_t* data, int len);
int PadSetActAlign(int port, uint8_t* data);

BOF3_PSYQ_EXTERN_C_END

#endif
