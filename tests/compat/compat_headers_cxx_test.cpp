#include <abs.h>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <inline_c.h>
#include <kernel.h>
#include <libcd.h>
#include <libetc.h>
#include <libgpu.h>
#include <libgte.h>
#include <libpad.h>
#include <libpress.h>
#include <libsnd.h>
#include <libspu.h>
#include <sys/types.h>

static_assert(sizeof(std::size_t) == sizeof(void*));
static_assert(sizeof(wchar_t) >= 2);
static_assert(sizeof(u_char) == 1 && sizeof(u_short) == 2 && sizeof(u_int) == 4 &&
              sizeof(u_long) == 4);

static_assert(sizeof(MATRIX) == 32 && offsetof(MATRIX, t) == 20);
static_assert(sizeof(VECTOR) == 16 && sizeof(SVECTOR) == 8 && sizeof(CVECTOR) == 4 &&
              sizeof(DVECTOR) == 4);
static_assert(sizeof(RECT) == 8 && sizeof(DR_ENV) == 64 && sizeof(DRAWENV) == 92 &&
              offsetof(DRAWENV, dr_env) == 28 && sizeof(DISPENV) == 20);
static_assert(sizeof(P_TAG) == 8 && offsetof(P_TAG, code) == 7);
static_assert(sizeof(POLY_F3) == 20 && sizeof(POLY_F4) == 24 && sizeof(POLY_FT3) == 32 &&
              sizeof(POLY_FT4) == 40 && offsetof(POLY_FT4, tpage) == 22);
static_assert(sizeof(POLY_G3) == 28 && sizeof(POLY_G4) == 36 && sizeof(POLY_GT3) == 40 &&
              sizeof(POLY_GT4) == 52 && offsetof(POLY_GT4, r3) == 40);
static_assert(sizeof(LINE_F2) == 16 && sizeof(LINE_G2) == 20 && sizeof(LINE_F3) == 24 &&
              sizeof(LINE_G3) == 32 && sizeof(LINE_F4) == 28 && sizeof(LINE_G4) == 40);
static_assert(sizeof(SPRT) == 20 && sizeof(SPRT_16) == 16 && sizeof(SPRT_8) == 16);
static_assert(sizeof(TILE) == 16 && sizeof(TILE_16) == 12 && sizeof(TILE_8) == 12 &&
              sizeof(TILE_1) == 12);
static_assert(sizeof(DR_MODE) == 12 && sizeof(DR_TWIN) == 12 && sizeof(DR_AREA) == 12 &&
              sizeof(DR_OFFSET) == 12 && sizeof(DR_MOVE) == 24 && sizeof(DR_LOAD) == 68 &&
              sizeof(DR_TPAGE) == 8 && sizeof(DR_STP) == 12 && sizeof(DR_MASK) == 12);
static_assert(sizeof(TIM_IMAGE) == (sizeof(void*) == 4 ? 20 : 40));

static_assert(sizeof(CdlLOC) == 4 && sizeof(CdlFILTER) == 4 && sizeof(CdlFILE) == 24 &&
              offsetof(CdlFILE, name) == 8);
static_assert(sizeof(SpuVolume) == 4 && sizeof(SpuVoiceAttr) == 64 &&
              offsetof(SpuVoiceAttr, addr) == 28 && sizeof(SpuReverbAttr) == 20 &&
              sizeof(SpuExtAttr) == 12 && sizeof(SpuCommonAttr) == 40);
static_assert(sizeof(VabHdr) == 32 && sizeof(ProgAtr) == 16 && sizeof(VagAtr) == 32);
static_assert(sizeof(DECDCTENV) == 256 && sizeof(EXEC) == 60);

int main()
{
    POLY_FT4 quad{};
    setPolyFT4(&quad);
    setaddr(&quad, 0x00abcdefU);

    std::uint32_t raw_tag = 0;
    std::memcpy(&raw_tag, &quad.tag, sizeof(raw_tag));
    if (raw_tag != 0x09abcdefU || getcode(&quad) != 0x2cU)
    {
        return 1;
    }

    bool ok = (ABS(-9) == 9) && (std::abs(-9) == 9) && (ONE == 4096) && (PADstart == 0x0800U) &&
              (CdlSetloc == 0x02) && (SPU_KEYCH(23) == 0x00800000U) && (SS_TICK60 == 1) &&
              (HwCPU == 0xf0000010U) && (PadStateStable == 6) &&
              (sizeof(&Psyz_GteCommand) == sizeof(void*));
    return ok ? 0 : 2;
}
