/* SPDX-License-Identifier: MIT */
#ifndef BOF3_COMPAT_PSYQ_LIBGTE_H
#define BOF3_COMPAT_PSYQ_LIBGTE_H

#include "_abi.h"

#include <stdint.h>

#define ONE 4096
#define TMPVTXNUM 16
#define OUTVTXNUM 10

typedef struct
{
    int16_t m[3][3];
    int32_t t[3];
} MATRIX;

typedef struct
{
    int32_t vx;
    int32_t vy;
    int32_t vz;
    int32_t pad;
} VECTOR;

typedef struct
{
    int16_t vx;
    int16_t vy;
    int16_t vz;
    int16_t pad;
} SVECTOR;

typedef struct
{
    uint8_t r;
    uint8_t g;
    uint8_t b;
    uint8_t cd;
} CVECTOR;

typedef struct
{
    int16_t vx;
    int16_t vy;
} DVECTOR;

typedef struct
{
    SVECTOR v;
    VECTOR sxyz;
    DVECTOR sxy;
    CVECTOR rgb;
    int16_t txuv;
    int16_t pad;
    int32_t chx;
    int32_t chy;
} EVECTOR;

typedef struct
{
    SVECTOR v;
    uint8_t uv[2];
    uint16_t pad;
    CVECTOR c;
    DVECTOR sxy;
    uint32_t sz;
} RVECTOR;

typedef struct
{
    SVECTOR* v;
    SVECTOR* n;
    SVECTOR* u;
    CVECTOR* c;
    uint32_t len;
} TMESH;

typedef struct
{
    SVECTOR* v;
    SVECTOR* n;
    SVECTOR* u;
    CVECTOR* c;
    uint32_t lenv;
    uint32_t lenh;
} QMESH;

BOF3_PSYQ_ASSERT_SIZE(MATRIX, MATRIX, 32);
BOF3_PSYQ_ASSERT_SIZE(VECTOR, VECTOR, 16);
BOF3_PSYQ_ASSERT_SIZE(SVECTOR, SVECTOR, 8);
BOF3_PSYQ_ASSERT_SIZE(CVECTOR, CVECTOR, 4);
BOF3_PSYQ_ASSERT_SIZE(DVECTOR, DVECTOR, 4);
BOF3_PSYQ_ASSERT_SIZE(EVECTOR, EVECTOR, 44);
BOF3_PSYQ_ASSERT_SIZE(RVECTOR, RVECTOR, 24);

BOF3_PSYQ_EXTERN_C_BEGIN

void InitGeom(void);
void EigenMatrix(MATRIX* m, MATRIX* t);

int32_t IsIdMatrix(MATRIX* m);
MATRIX* MulMatrix0(MATRIX* m0, MATRIX* m1, MATRIX* m2);
MATRIX* MulRotMatrix0(MATRIX* m0, MATRIX* m1);
MATRIX* MulMatrix(MATRIX* m0, MATRIX* m1);
MATRIX* MulMatrix2(MATRIX* m0, MATRIX* m1);
MATRIX* MulRotMatrix(MATRIX* m0);
MATRIX* SetMulMatrix(MATRIX* m0, MATRIX* m1);
MATRIX* SetMulRotMatrix(MATRIX* m0);
VECTOR* ApplyMatrix(MATRIX* m, SVECTOR* v0, VECTOR* v1);
VECTOR* ApplyRotMatrix(SVECTOR* v0, VECTOR* v1);
VECTOR* ApplyRotMatrixLV(VECTOR* v0, VECTOR* v1);
VECTOR* ApplyMatrixLV(MATRIX* m, VECTOR* v0, VECTOR* v1);
SVECTOR* ApplyMatrixSV(MATRIX* m, SVECTOR* v0, SVECTOR* v1);
MATRIX* RotMatrix(SVECTOR* r, MATRIX* m);
MATRIX* RotMatrixXZY(SVECTOR* r, MATRIX* m);
MATRIX* RotMatrixYXZ(SVECTOR* r, MATRIX* m);
MATRIX* RotMatrixYZX(SVECTOR* r, MATRIX* m);
MATRIX* RotMatrixZXY(SVECTOR* r, MATRIX* m);
MATRIX* RotMatrixZYX(SVECTOR* r, MATRIX* m);
MATRIX* RotMatrix_gte(SVECTOR* r, MATRIX* m);
MATRIX* RotMatrixYXZ_gte(SVECTOR* r, MATRIX* m);
MATRIX* RotMatrixZYX_gte(SVECTOR* r, MATRIX* m);
MATRIX* RotMatrixC(SVECTOR* r, MATRIX* m);
MATRIX* RotMatrixX(int32_t r, MATRIX* m);
MATRIX* RotMatrixY(int32_t r, MATRIX* m);
MATRIX* RotMatrixZ(int32_t r, MATRIX* m);
MATRIX* TransMatrix(MATRIX* m, VECTOR* v);
MATRIX* ScaleMatrix(MATRIX* m, VECTOR* v);
MATRIX* ScaleMatrixL(MATRIX* m, VECTOR* v);
MATRIX* TransposeMatrix(MATRIX* m0, MATRIX* m1);
MATRIX* CompMatrix(MATRIX* m0, MATRIX* m1, MATRIX* m2);
MATRIX* CompMatrixLV(MATRIX* m0, MATRIX* m1, MATRIX* m2);

void MatrixNormal(MATRIX* m, MATRIX* n);
void MatrixNormal_0(MATRIX* m, MATRIX* n);
void MatrixNormal_1(MATRIX* m, MATRIX* n);
void MatrixNormal_2(MATRIX* m, MATRIX* n);

void SetRotMatrix(MATRIX* m);
void SetLightMatrix(MATRIX* m);
void SetColorMatrix(MATRIX* m);
void SetTransMatrix(MATRIX* m);
void PushMatrix(void);
void PopMatrix(void);
void ReadRotMatrix(MATRIX* m);
void ReadLightMatrix(MATRIX* m);
void ReadColorMatrix(MATRIX* m);
void SetRGBcd(CVECTOR* v);
void SetBackColor(int32_t rbk, int32_t gbk, int32_t bbk);
void SetFarColor(int32_t rfc, int32_t gfc, int32_t bfc);
void SetGeomOffset(int32_t ofx, int32_t ofy);
void SetGeomScreen(int32_t h);
void ReadSZfifo3(int32_t* sz0, int32_t* sz1, int32_t* sz2);
void ReadSZfifo4(int32_t* szx, int32_t* sz0, int32_t* sz1, int32_t* sz2);
void ReadSXSYfifo(int32_t* sxy0, int32_t* sxy1, int32_t* sxy2);
void ReadRGBfifo(CVECTOR* v0, CVECTOR* v1, CVECTOR* v2);
void ReadGeomOffset(int32_t* ofx, int32_t* ofy);
int32_t ReadGeomScreen(void);
void SetFogNear(int32_t a, int32_t h);
void SetFogNearFar(int32_t a, int32_t b, int32_t h);
void SetDQA(int32_t iDQA);
void SetDQB(int32_t iDQB);

void RotTrans(SVECTOR* v0, VECTOR* v1, int32_t* flag);
void RotTransSV(SVECTOR* v0, SVECTOR* v1, int32_t* flag);
int32_t RotTransPers(SVECTOR* v0, int32_t* sxy, int32_t* p, int32_t* flag);
int32_t RotTransPers3(SVECTOR* v0, SVECTOR* v1, SVECTOR* v2, int32_t* sxy0, int32_t* sxy1,
                      int32_t* sxy2, int32_t* p, int32_t* flag);
int32_t RotTransPers4(SVECTOR* v0, SVECTOR* v1, SVECTOR* v2, SVECTOR* v3, int32_t* sxy0,
                      int32_t* sxy1, int32_t* sxy2, int32_t* sxy3, int32_t* p, int32_t* flag);
int32_t RotAverage3(SVECTOR* v0, SVECTOR* v1, SVECTOR* v2, int32_t* sxy0, int32_t* sxy1,
                    int32_t* sxy2, int32_t* p, int32_t* flag);
int32_t RotAverage4(SVECTOR* v0, SVECTOR* v1, SVECTOR* v2, SVECTOR* v3, int32_t* sxy0,
                    int32_t* sxy1, int32_t* sxy2, int32_t* sxy3, int32_t* p, int32_t* flag);
int32_t RotNclip3(SVECTOR* v0, SVECTOR* v1, SVECTOR* v2, int32_t* sxy0, int32_t* sxy1,
                  int32_t* sxy2, int32_t* p, int32_t* otz, int32_t* flag);
int32_t RotNclip4(SVECTOR* v0, SVECTOR* v1, SVECTOR* v2, SVECTOR* v3, int32_t* sxy0, int32_t* sxy1,
                  int32_t* sxy2, int32_t* sxy3, int32_t* p, int32_t* otz, int32_t* flag);
int32_t NormalClip(int32_t sxy0, int32_t sxy1, int32_t sxy2);
int32_t AverageZ3(int32_t sz0, int32_t sz1, int32_t sz2);
int32_t AverageZ4(int32_t sz0, int32_t sz1, int32_t sz2, int32_t sz3);

void LocalLight(SVECTOR* v0, VECTOR* v1);
void LightColor(VECTOR* v0, VECTOR* v1);
void DpqColorLight(VECTOR* v0, CVECTOR* v1, int32_t p, CVECTOR* v2);
void DpqColor(CVECTOR* v0, int32_t p, CVECTOR* v1);
void DpqColor3(CVECTOR* v0, CVECTOR* v1, CVECTOR* v2, int32_t p, CVECTOR* v3, CVECTOR* v4,
               CVECTOR* v5);
void Intpl(VECTOR* v0, int32_t p, CVECTOR* v1);
void NormalColor(SVECTOR* v0, CVECTOR* v1);
void NormalColor3(SVECTOR* v0, SVECTOR* v1, SVECTOR* v2, CVECTOR* v3, CVECTOR* v4, CVECTOR* v5);
void NormalColorDpq(SVECTOR* v0, CVECTOR* v1, int32_t p, CVECTOR* v2);
void NormalColorDpq3(SVECTOR* v0, SVECTOR* v1, SVECTOR* v2, CVECTOR* v3, int32_t p, CVECTOR* v4,
                     CVECTOR* v5, CVECTOR* v6);
void NormalColorCol(SVECTOR* v0, CVECTOR* v1, CVECTOR* v2);
void NormalColorCol3(SVECTOR* v0, SVECTOR* v1, SVECTOR* v2, CVECTOR* v3, CVECTOR* v4, CVECTOR* v5,
                     CVECTOR* v6);
void ColorDpq(VECTOR* v0, CVECTOR* v1, int32_t p, CVECTOR* v2);
void ColorCol(VECTOR* v0, CVECTOR* v1, CVECTOR* v2);

void OuterProduct0(VECTOR* v0, VECTOR* v1, VECTOR* v2);
void OuterProduct12(VECTOR* v0, VECTOR* v1, VECTOR* v2);
int32_t SquareRoot0(int32_t a);
int32_t SquareRoot12(int32_t a);
void Square0(VECTOR* v0, VECTOR* v1);
void Square12(VECTOR* v0, VECTOR* v1);
int32_t VectorNormal(VECTOR* v0, VECTOR* v1);
int32_t VectorNormalS(VECTOR* v0, SVECTOR* v1);
int32_t VectorNormalSS(SVECTOR* v0, SVECTOR* v1);

int32_t rsin(int32_t a);
int32_t rcos(int32_t a);
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wbuiltin-declaration-mismatch"
#endif
int32_t csqrt(int32_t a);
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic pop
#endif
int32_t ratan2(int32_t y, int32_t x);

void LoadAverage12(VECTOR* v0, VECTOR* v1, int32_t p0, int32_t p1, VECTOR* v2);
void LoadAverageShort12(SVECTOR* v0, SVECTOR* v1, int32_t p0, int32_t p1, SVECTOR* v2);
void LoadAverageByte(uint8_t* v0, uint8_t* v1, int32_t p0, int32_t p1, uint8_t* v2);
void LoadAverageCol(uint8_t* v0, uint8_t* v1, int32_t p0, int32_t p1, uint8_t* v2);

BOF3_PSYQ_EXTERN_C_END

#endif
