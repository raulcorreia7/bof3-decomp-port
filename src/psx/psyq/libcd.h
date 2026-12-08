/* SPDX-License-Identifier: MIT */
#ifndef BOF3_COMPAT_PSYQ_LIBCD_H
#define BOF3_COMPAT_PSYQ_LIBCD_H

#include "_abi.h"

#include <stdint.h>

#define CdlNop 0x01
#define CdlSetloc 0x02
#define CdlPlay 0x03
#define CdlForward 0x04
#define CdlBackward 0x05
#define CdlReadN 0x06
#define CdlStandby 0x07
#define CdlStop 0x08
#define CdlPause 0x09
#define CdlMute 0x0b
#define CdlDemute 0x0c
#define CdlSetfilter 0x0d
#define CdlSetmode 0x0e
#define CdlGetparam 0x0f
#define CdlGetlocL 0x10
#define CdlGetlocP 0x11
#define CdlGetTN 0x13
#define CdlGetTD 0x14
#define CdlSeekL 0x15
#define CdlSeekP 0x16
#define CdlReadS 0x1b

#define CdlNoIntr 0x00
#define CdlDataReady 0x01
#define CdlComplete 0x02
#define CdlAcknowledge 0x03
#define CdlDataEnd 0x04
#define CdlDiskError 0x05

#define CdlStatError 0x01
#define CdlStatStandby 0x02
#define CdlStatSeekError 0x04
#define CdlStatShellOpen 0x10
#define CdlStatRead 0x20
#define CdlStatSeek 0x40
#define CdlStatPlay 0x80

#define CdlModeDA 0x01
#define CdlModeAP 0x02
#define CdlModeRept 0x04
#define CdlModeSF 0x08
#define CdlModeSize0 0x10
#define CdlModeSize1 0x20
#define CdlModeRT 0x40
#define CdlModeSpeed 0x80
#define CdlModeStream 0x100
#define CdlModeStream2 0x120

typedef struct
{
    uint8_t minute;
    uint8_t second;
    uint8_t sector;
    uint8_t track;
} CdlLOC;

typedef struct
{
    uint8_t file;
    uint8_t chan;
    uint16_t pad;
} CdlFILTER;

typedef struct
{
    CdlLOC pos;
    uint32_t size;
    char name[16];
} CdlFILE;

typedef struct
{
    uint8_t val0;
    uint8_t val1;
    uint8_t val2;
    uint8_t val3;
} CdlATV;

typedef void (*CdlCB)(uint8_t status, uint8_t* result);

BOF3_PSYQ_ASSERT_SIZE(CdlLOC, CdlLOC, 4);
BOF3_PSYQ_ASSERT_SIZE(CdlFILTER, CdlFILTER, 4);
BOF3_PSYQ_ASSERT_SIZE(CdlFILE, CdlFILE, 24);
BOF3_PSYQ_ASSERT_SIZE(CdlATV, CdlATV, 4);

#define CdPause() CdControl(CdlPause, 0, 0)
#define CdSeekP(p) CdControl(CdlSeekP, (uint8_t*)(p), 0)

BOF3_PSYQ_EXTERN_C_BEGIN

int CdInit(void);
int CdReset(int mode);
int CdStatus(void);
int CdMode(void);
int CdLastCom(void);
CdlLOC* CdLastPos(void);

int CdControl(uint8_t com, uint8_t* param, uint8_t* result);
int CdControlB(uint8_t com, uint8_t* param, uint8_t* result);
int CdControlF(uint8_t com, uint8_t* param);
int CdSync(int mode, uint8_t* result);
int CdReady(int mode, uint8_t* result);

CdlCB CdSyncCallback(CdlCB func);
CdlCB CdReadyCallback(CdlCB func);
CdlCB CdReadCallback(CdlCB func);

int CdGetSector(void* madr, int size);
int CdGetSector2(void* madr, int size);
int CdDataSync(int mode);

int CdRead(int sectors, uint32_t* buf, int mode);
int CdRead2(int32_t mode);
int CdReadSync(int mode, uint8_t* result);

CdlFILE* CdSearchFile(CdlFILE* fp, char* name);
int CdPosToInt(CdlLOC* p);
CdlLOC* CdIntToPos(int i, CdlLOC* p);
int CdMix(CdlATV* vol);
int CdSetDebug(int level);

void StSetRing(uint32_t* ring_addr, uint32_t ring_size);
void StClearRing(void);
void StUnSetRing(void);
uint32_t StFreeRing(uint32_t* base);
void StSetStream(uint32_t mode, uint32_t start_frame, uint32_t end_frame, void (*func1)(void),
                 void (*func2)(void));
void StSetMask(uint32_t mask, uint32_t start, uint32_t end);
void StCdInterrupt(void);
int32_t StGetNext(uint32_t** addr, uint32_t** header);
int32_t StGetNextS(uint32_t** addr, uint32_t** header);

BOF3_PSYQ_EXTERN_C_END

#endif
