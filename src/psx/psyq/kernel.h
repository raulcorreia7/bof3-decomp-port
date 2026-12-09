/* SPDX-License-Identifier: MIT */
#ifndef PSYQ_KERNEL_H
#define PSYQ_KERNEL_H

#include "_abi.h"

#include <stddef.h>
#include <stdint.h>

#define HwVBLANK 0xf0000001u
#define HwGPU 0xf0000002u
#define HwCdRom 0xf0000003u
#define HwDMAC 0xf0000004u
#define HwRTC0 0xf0000005u
#define HwRTC1 0xf0000006u
#define HwRTC2 0xf0000007u
#define HwCNTL 0xf0000008u
#define HwSPU 0xf0000009u
#define HwPIO 0xf000000au
#define HwSIO 0xf000000bu
#define HwCPU 0xf0000010u
#define HwCARD 0xf0000011u
#define HwCARD_0 0xf0000012u
#define HwCARD_1 0xf0000013u
#define SwCARD 0xf4000001u
#define SwMATH 0xf4000002u

#define DescEv 0xf1000000u
#define RCntCNT0 0xf2000000u
#define RCntCNT1 0xf2000001u
#define RCntCNT2 0xf2000002u
#define RCntCNT3 0xf2000003u

#define EvSpINT 0x00000002
#define EvSpIOE 0x00000004
#define EvSpTIMOUT 0x00000100
#define EvSpTRAP 0x00001000
#define EvSpNEW 0x00002000
#define EvSpERROR 0x00008000

#define EvMdINTR 0x1000
#define EvMdNOINTR 0x2000

#define EvStUNUSED 0x0000
#define EvStWAIT 0x1000
#define EvStACTIVE 0x2000
#define EvStALREADY 0x4000

#define RCntMdINTR 0x1000
#define RCntMdSC 0x0001

#define CAUSE_BD 0x80000000u
#define CAUSE_CEMASK 0x30000000u
#define CAUSE_CESHIFT 28
#define CAUSE_IPMASK 0x0000ff00u
#define CAUSE_IPSHIFT 8
#define CAUSE_EXCMASK 0x0000003cu
#define CAUSE_EXCSHIFT 2

struct ToT
{
    void* head;
    int32_t size;
};

struct TCB
{
    int32_t status;
    int32_t mode;
    uint32_t reg[40];
    int32_t system[6];
};

struct TCBH
{
    struct TCB* entry;
    int32_t flag;
};

struct EvCB
{
    uint32_t desc;
    int32_t status;
    int32_t spec;
    int32_t mode;
    int32_t (*FHandler)(void);
    int32_t system[2];
};

struct EXEC
{
    uint32_t pc0;
    uint32_t gp0;
    uint32_t t_addr;
    uint32_t t_size;
    uint32_t d_addr;
    uint32_t d_size;
    uint32_t b_addr;
    uint32_t b_size;
    uint32_t s_addr;
    uint32_t s_size;
    uint32_t sp;
    uint32_t fp;
    uint32_t gp;
    uint32_t ret;
    uint32_t base;
};

struct XF_HDR
{
    char key[8];
    uint32_t text;
    uint32_t data;
    struct EXEC exec;
    char title[60];
};

struct DIRENTRY
{
    char name[20];
    int32_t attr;
    int32_t size;
    struct DIRENTRY* next;
    int32_t head;
    char system[4];
};

PSYQ_ASSERT_SIZE(TCB, struct TCB, 192);
PSYQ_ASSERT_SIZE(EXEC, struct EXEC, 60);
PSYQ_ASSERT_SIZE(XF_HDR, struct XF_HDR, 136);

PSYQ_EXTERN_C_BEGIN

int32_t OpenEvent(uint32_t desc, int32_t spec, int32_t mode, int32_t (*func)(void));
int32_t CloseEvent(int32_t event);
int32_t EnableEvent(int32_t event);
int32_t DisableEvent(int32_t event);
int32_t WaitEvent(int32_t event);
int32_t TestEvent(int32_t event);
void DeliverEvent(uint32_t ev1, int32_t ev2);

void PS1_EnterCriticalSection(void);
void PS1_ExitCriticalSection(void);
#ifndef __cplusplus
#undef EnterCriticalSection
#undef ExitCriticalSection
#define EnterCriticalSection PS1_EnterCriticalSection
#define ExitCriticalSection PS1_ExitCriticalSection
#endif
void Exception(void);

int32_t OpenTh(int32_t (*func)(void), uint32_t sp, uint32_t gp);
int32_t CloseTh(int32_t thread);
int32_t ChangeTh(int32_t thread);

int32_t Load(char* name, struct EXEC* header);
int32_t Exec(struct EXEC* header, int32_t argc, char** argv);
int32_t LoadExec(char* name, uint32_t s_addr, uint32_t s_size);

uint32_t SetSp(uint32_t sp);
uint32_t GetSp(void);
void FlushCache(void);
void ChangeClearPAD(psx_long_t val);

void InitCARD(psx_long_t val);
psx_long_t StartCARD(void);
psx_long_t StopCARD(void);
void _bu_init(void);
int32_t _card_info(int32_t chan);
int32_t _card_load(int32_t chan);
int32_t _card_auto(int32_t val);
psx_long_t _card_clear(psx_long_t chan);
int32_t _card_read(int32_t chan, int32_t block, uint8_t* buf);
int32_t _card_write(int32_t chan, int32_t block, uint8_t* buf);
int32_t _card_status(int32_t drv);
int32_t _card_wait(int32_t drv);
void _new_card(void);

#ifdef _WIN32
int PsxBackend_Open(const char* devname, int flag, ...);
int PsxBackend_Read(int fd, void* buf, unsigned int n);
int PsxBackend_Write(int fd, const void* buf, unsigned int n);
#else
int PsxBackend_Open(const char* devname, int flag);
psx_long_t PsxBackend_Read(psx_long_t fd, void* buf, psx_long_t n);
int PsxBackend_Write(int fd, char* buf, int n);
#endif
int PsxBackend_Close(int fd);
psx_ulong_t PsxBackend_Lseek(int fd, unsigned int offset, int flag);
#ifndef __cplusplus
#undef open
#undef close
#undef read
#undef write
#undef lseek
#define open PsxBackend_Open
#define close PsxBackend_Close
#define read PsxBackend_Read
#define write PsxBackend_Write
#define lseek PsxBackend_Lseek
#endif
psx_long_t format(char* fs);
psx_long_t erase(char* name);
struct DIRENTRY* firstfile(char* name, struct DIRENTRY* dir);
struct DIRENTRY* nextfile(struct DIRENTRY* dir);
int32_t cd(char* name);

PSYQ_EXTERN_C_END

#endif
