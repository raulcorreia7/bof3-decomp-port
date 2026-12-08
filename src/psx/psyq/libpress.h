/* SPDX-License-Identifier: MIT */
#ifndef BOF3_COMPAT_PSYQ_LIBPRESS_H
#define BOF3_COMPAT_PSYQ_LIBPRESS_H

#include "_abi.h"

#include <stdint.h>

typedef uint16_t DECDCTTAB[34816];

typedef struct
{
    uint8_t iq_y[64];
    uint8_t iq_c[64];
    int16_t dct[64];
} DECDCTENV;

typedef struct
{
    int16_t* src;
    int16_t* dest;
    int16_t* work;
    int32_t size;
    int32_t loop_start;
    int8_t loop;
    int8_t byte_code;
    int16_t work_size;
} ENCSPUENV;

BOF3_PSYQ_ASSERT_SIZE(DECDCTENV, DECDCTENV, 256);

BOF3_PSYQ_EXTERN_C_BEGIN

void DecDCTReset(int mode);
DECDCTENV* DecDCTGetEnv(DECDCTENV* env);
DECDCTENV* DecDCTPutEnv(DECDCTENV* env);
int DecDCTBufSize(uint32_t* bs);
int DecDCTvlc(uint32_t* bs, uint32_t* buf);
int DecDCTvlc2(uint32_t* bs, uint32_t* buf, DECDCTTAB table);
int DecDCTvlcSize(int size);
int DecDCTvlcSize2(int size);
void DecDCTvlcBuild(uint16_t* table);
void DecDCTin(uint32_t* buf, int mode);
void DecDCTout(uint32_t* buf, int size);
int DecDCTinSync(int mode);
int DecDCToutSync(int mode);
int DecDCTinCallback(void (*func)(void));
int DecDCToutCallback(void (*func)(void));

BOF3_PSYQ_EXTERN_C_END

#endif
