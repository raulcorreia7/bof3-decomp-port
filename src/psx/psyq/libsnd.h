/* SPDX-License-Identifier: MIT */
#ifndef PSYQ_LIBSND_H
#define PSYQ_LIBSND_H

#include "_abi.h"
#include "sys/types.h"

#include <stddef.h>
#include <stdint.h>

#if UINTPTR_MAX > 0xFFFFFFFFu
#define SS_SEQ_TABSIZ 192
#else
#define SS_SEQ_TABSIZ 176
#endif

#define SSPLAY_PAUSE 0
#define SSPLAY_PLAY 1
#define SSPLAY_INFINITY 0

#define SS_IMMEDIATE 0
#define SS_WAIT_COMPLETED 1

#define SS_MIX 0
#define SS_SOFF 0
#define SS_SON 1
#define SS_SERIAL_A 0
#define SS_SERIAL_B 1

#define SS_TICK60 1
#define SS_TICK240 2
#define SS_TICK120 3
#define SS_TICK50 4
#define SS_TICKVSYNC 5

#define SS_REV_TYPE_OFF 0
#define SS_REV_TYPE_ROOM 1
#define SS_REV_TYPE_STUDIO_A 2
#define SS_REV_TYPE_STUDIO_B 3
#define SS_REV_TYPE_STUDIO_C 4
#define SS_REV_TYPE_HALL 5
#define SS_REV_TYPE_SPACE 6
#define SS_REV_TYPE_ECHO 7
#define SS_REV_TYPE_DELAY 8
#define SS_REV_TYPE_PIPE 9

#define CC_NUMBER 0
#define CC_BANKCHANGE 1
#define CC_DATAENTRY 2
#define CC_MAINVOL 3
#define CC_PANPOT 4
#define CC_EXPRESSION 5
#define CC_DAMPER 5
#define CC_NRPN1 6
#define CC_NRPN2 7
#define CC_RPN1 8
#define CC_RPN2 9
#define CC_EXTERNAL 10
#define CC_RESETALL 11

typedef struct VabHdr
{
    int32_t form;
    int32_t ver;
    int32_t id;
    uint32_t fsize;
    uint16_t reserved0;
    uint16_t ps;
    uint16_t ts;
    uint16_t vs;
    uint8_t mvol;
    uint8_t pan;
    uint8_t attr1;
    uint8_t attr2;
    uint32_t reserved1;
} VabHdr;

typedef struct ProgAtr
{
    uint8_t tones;
    uint8_t mvol;
    uint8_t prior;
    uint8_t mode;
    uint8_t mpan;
    int8_t reserved0;
    int16_t attr;
    uint32_t reserved1;
    uint32_t reserved2;
} ProgAtr;

typedef struct VagAtr
{
    uint8_t prior;
    uint8_t mode;
    uint8_t vol;
    uint8_t pan;
    uint8_t center;
    uint8_t shift;
    uint8_t min;
    uint8_t max;
    uint8_t vibW;
    uint8_t vibT;
    uint8_t porW;
    uint8_t porT;
    uint8_t pbmin;
    uint8_t pbmax;
    uint8_t reserved1;
    uint8_t reserved2;
    uint16_t adsr1;
    uint16_t adsr2;
    int16_t prog;
    int16_t vag;
    int16_t reserved[4];
} VagAtr;

typedef struct
{
    uint16_t left;
    uint16_t right;
} SndVolume;

typedef void (*SsMarkCallbackProc)(int16_t seq_access_num, int16_t seq_num, int16_t data);

#if !defined(__cplusplus) && (!defined(__STDC_VERSION__) || __STDC_VERSION__ < 202311L)
typedef struct
{
    void (*noteon)();
    void (*programchange)();
    void (*pitchbend)();
    void (*metaevent)();
    void (*control[13])();
    void (*ccentry[20])();
} _SsFCALL;
#else
typedef struct
{
    void (*noteon)(int16_t seq_access_num, int16_t seq_num, uint8_t note, uint8_t voll);
    void (*programchange)(int16_t seq_access_num, int16_t seq_num, uint8_t prog);
    void (*pitchbend)(int16_t seq_access_num, int16_t seq_num);
    void (*metaevent)(int16_t seq_access_num, int16_t seq_num, uint8_t event);
    void (*control[13])(int16_t seq_access_num, int16_t seq_num, uint8_t val);
    void (*ccentry[20])(int16_t seq_access_num, int16_t seq_num, uint8_t val);
} _SsFCALL;
#endif

PSYQ_ASSERT_SIZE(VabHdr, VabHdr, 32);
PSYQ_ASSERT_SIZE(ProgAtr, ProgAtr, 16);
PSYQ_ASSERT_SIZE(VagAtr, VagAtr, 32);
PSYQ_ASSERT_SIZE(SndVolume, SndVolume, 4);

PSYQ_EXTERN_C_BEGIN

extern _SsFCALL SsFCALL;

void SsInit(void);
void SsInitHot(void);
void SsEnd(void);
void SsStart(void);
void SsStart2(void);
void SsQuit(void);
void SsSetTableSize(char* table, int16_t s_max, int16_t t_max);
void SsSetTickMode(psx_long_t tick_mode);
void SsSeqCalledTbyT(void);

int16_t SsVabOpenHead(uint8_t* addr, int16_t vabid);
int16_t SsVabOpenHeadSticky(uint8_t* addr, int16_t vabid, uint32_t sbaddr);
int16_t SsVabTransBody(uint8_t* addr, int16_t vabid);
int16_t SsVabTransBodyPartly(uint8_t* addr, uint32_t bufsize, int16_t vabid);
int16_t SsVabTransCompleted(int16_t immediateFlag);
void SsVabClose(int16_t vabid);

int16_t SsSeqOpen(uint32_t* addr, int16_t vab_id);
void SsSeqPlay(int16_t seq_access_num, int8_t play_mode, int16_t l_count);
void SsSeqPause(int16_t seq_access_num);
void SsSeqReplay(int16_t seq_access_num);
void SsSeqStop(int16_t seq_access_num);
void SsSeqClose(int16_t seq_access_num);
void SsSeqSetVol(int16_t seq_access_num, int16_t voll, int16_t volr);
void SsSeqSetCrescendo(int16_t seq_access_num, int16_t vol, psx_long_t v_time);
void SsSeqSetDecrescendo(int16_t seq_access_num, int16_t vol, psx_long_t v_time);

int16_t SsSepOpen(uint32_t* addr, int16_t vab_id, int16_t seq_cnt);
int16_t SsSepOpenJ(uint32_t* addr, int16_t vab_id, int16_t seq_cnt);
void SsSepPlay(int16_t sep_access_num, int16_t seq_num, int8_t play_mode, int16_t l_count);
void SsSepPause(int16_t sep_access_num, int16_t seq_num);
void SsSepReplay(int16_t sep_access_num, int16_t seq_num);
void SsSepStop(int16_t sep_access_num, int16_t seq_num);
void SsSepClose(int16_t sep_access_num);
void SsSepSetVol(int16_t sep_access_num, int16_t seq_num, int16_t voll, int16_t volr);
void SsSepSetCrescendo(int16_t sep_access_num, int16_t seq_num, int16_t vol, psx_long_t v_time);
void SsSepSetDecrescendo(int16_t sep_access_num, int16_t seq_num, int16_t vol, psx_long_t v_time);

int16_t SsIsEos(int16_t seq_access_num, int16_t seq_num);
void SsSetMVol(int16_t voll, int16_t volr);
void SsGetMVol(SndVolume* m_vol);
void SsSetRVol(int16_t voll, int16_t volr);
void SsGetRVol(SndVolume* r_vol);
void SsSetMute(int8_t mode);
int8_t SsGetMute(void);
void SsSetSerialAttr(int8_t s_num, int8_t attr, int8_t mode);
void SsSetSerialVol(int8_t s_num, int16_t voll, int16_t volr);
void SsSetMono(void);
void SsSetStereo(void);
int8_t SsSetReservedVoice(int8_t voices);
void SsSetAutoKeyOffMode(int16_t mode);
void SsSetMarkCallback(int16_t seq_access_num, int16_t seq_num, SsMarkCallbackProc proc);

int16_t SsUtKeyOnV(int16_t voice, int16_t vabId, int16_t prog, int16_t tone, int16_t note,
                   int16_t fine, int16_t voll, int16_t volr);
int16_t SsUtKeyOffV(int16_t voice);
void SsUtAllKeyOff(int16_t mode);
int16_t SsUtSetDetVVol(int16_t vc, int16_t voll, int16_t volr);
int16_t SsUtAutoVol(int16_t vc, int16_t start_vol, int16_t end_vol, int16_t delta_time);
int16_t SsUtAutoPan(int16_t vc, int16_t start_pan, int16_t end_pan, int16_t delta_time);
int16_t SsUtSetReverbType(int16_t type);
int16_t SsUtGetReverbType(void);
void SsUtReverbOn(void);
void SsUtReverbOff(void);
void SsUtSetReverbDepth(int16_t ldepth, int16_t rdepth);
void SsUtSetReverbFeedback(int16_t feedback);
void SsUtSetReverbDelay(int16_t delay);

void _SsNoteOn(int16_t seq_access_num, int16_t seq_num, uint8_t note, uint8_t voll);
void _SsSetProgramChange(int16_t seq_access_num, int16_t seq_num, uint8_t prog);
void _SsSetControlChange(int16_t seq_access_num, int16_t seq_num, uint8_t control);
void _SsSetPitchBend(int16_t seq_access_num, int16_t seq_num);
void _SsGetMetaEvent(int16_t seq_access_num, int16_t seq_num, uint8_t event);
void _SsContMainVol(int16_t seq_access_num, int16_t seq_num, uint8_t vol);
void _SsContPanpot(int16_t seq_access_num, int16_t seq_num, uint8_t pan);
void _SsContDamper(int16_t seq_access_num, int16_t seq_num, uint8_t val);
void _SsContDataEntry(int16_t seq_access_num, int16_t seq_num, uint8_t val);
void _SsContNrpn1(int16_t seq_access_num, int16_t seq_num, uint8_t val);
void _SsContNrpn2(int16_t seq_access_num, int16_t seq_num, uint8_t val);
void _SsContRpn1(int16_t seq_access_num, int16_t seq_num, uint8_t val);
void _SsContRpn2(int16_t seq_access_num, int16_t seq_num, uint8_t val);

PSYQ_EXTERN_C_END

#endif
