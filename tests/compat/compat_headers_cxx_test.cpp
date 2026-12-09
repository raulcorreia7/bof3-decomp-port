#include <_backend.h>
#include <abs.h>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <inline_c.h> // IWYU pragma: keep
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
static_assert(sizeof(RECT) == 8 && sizeof(DR_ENV) == PSYQ_OT_SIZE(68) &&
              sizeof(DRAWENV) == PSYQ_OT_SIZE(PSYQ_OT_SIZE(28) + PSYQ_OT_SIZE(68)) &&
              offsetof(DRAWENV, dr_env) == PSYQ_OT_SIZE(28) && sizeof(DISPENV) == 20);
static_assert(sizeof(P_TAG) == PSYQ_OT_SIZE(12) && offsetof(P_TAG, code) == 11);
static_assert(sizeof(POLY_F3) == PSYQ_OT_SIZE(24) && sizeof(POLY_F4) == PSYQ_OT_SIZE(28) &&
              sizeof(POLY_FT3) == PSYQ_OT_SIZE(36) && sizeof(POLY_FT4) == PSYQ_OT_SIZE(44) &&
              offsetof(POLY_FT4, tpage) == 26);
static_assert(sizeof(POLY_G3) == PSYQ_OT_SIZE(32) && sizeof(POLY_G4) == PSYQ_OT_SIZE(40) &&
              sizeof(POLY_GT3) == PSYQ_OT_SIZE(44) && sizeof(POLY_GT4) == PSYQ_OT_SIZE(56) &&
              offsetof(POLY_GT4, r3) == 44);
static_assert(sizeof(LINE_F2) == PSYQ_OT_SIZE(20) && sizeof(LINE_G2) == PSYQ_OT_SIZE(24) &&
              sizeof(LINE_F3) == PSYQ_OT_SIZE(28) && sizeof(LINE_G3) == PSYQ_OT_SIZE(36) &&
              sizeof(LINE_F4) == PSYQ_OT_SIZE(32) && sizeof(LINE_G4) == PSYQ_OT_SIZE(44));
static_assert(sizeof(SPRT) == PSYQ_OT_SIZE(24) && sizeof(SPRT_16) == PSYQ_OT_SIZE(20) &&
              sizeof(SPRT_8) == PSYQ_OT_SIZE(20));
static_assert(sizeof(TILE) == PSYQ_OT_SIZE(20) && sizeof(TILE_16) == PSYQ_OT_SIZE(16) &&
              sizeof(TILE_8) == PSYQ_OT_SIZE(16) && sizeof(TILE_1) == PSYQ_OT_SIZE(16));
static_assert(sizeof(DR_MODE) == PSYQ_OT_SIZE(16) && sizeof(DR_TWIN) == PSYQ_OT_SIZE(16) &&
              sizeof(DR_AREA) == PSYQ_OT_SIZE(16) && sizeof(DR_OFFSET) == PSYQ_OT_SIZE(16) &&
              sizeof(DR_MOVE) == PSYQ_OT_SIZE(28) && sizeof(DR_LOAD) == PSYQ_OT_SIZE(72) &&
              sizeof(DR_TPAGE) == PSYQ_OT_SIZE(12) && sizeof(DR_STP) == PSYQ_OT_SIZE(16) &&
              sizeof(DR_MASK) == PSYQ_OT_SIZE(16));
static_assert(sizeof(TIM_IMAGE) == (sizeof(void*) == 4 ? 20 : 40));

static_assert(sizeof(CdlLOC) == 4 && sizeof(CdlFILTER) == 4 && sizeof(CdlFILE) == 24 &&
              offsetof(CdlFILE, name) == 8);
static_assert(sizeof(SpuVolume) == 4 && sizeof(SpuVoiceAttr) == 64 &&
              offsetof(SpuVoiceAttr, addr) == 28 && sizeof(SpuReverbAttr) == 20 &&
              sizeof(SpuExtAttr) == 12 && sizeof(SpuCommonAttr) == 40);
static_assert(sizeof(VabHdr) == 32 && sizeof(ProgAtr) == 16 && sizeof(VagAtr) == 32);
static_assert(sizeof(DECDCTENV) == 256 && sizeof(EXEC) == 60);

int RunCompatHeadersCxxTest()
{
    POLY_FT4 quad{};
    setPolyFT4(&quad);
    setaddr(&quad, 0x00abcdefU);

    std::uint64_t raw_tag = 0;
    std::memcpy(&raw_tag, &quad.tag, sizeof(raw_tag));
    if (raw_tag != 0x0900000000abcdefULL || getcode(&quad) != 0x2cU)
    {
        return 1;
    }

    constexpr int kOne = ONE;
    constexpr int kSetloc = CdlSetloc;
    constexpr int kTick60 = SS_TICK60;
    constexpr unsigned kHwCpu = HwCPU;
    constexpr int kPadStable = PadStateStable;
    static_assert(kOne == 4096);
    static_assert(PADstart == 0x0800U);
    static_assert(kSetloc == 0x02);
    static_assert(SPU_KEYCH(23) == 0x00800000U);
    static_assert(kTick60 == 1);
    static_assert(kHwCpu == 0xf0000010U);
    static_assert(kPadStable == 6);
    static_assert(sizeof(&PsxBackend_GteCommand) == sizeof(void*));
    volatile int neg_nine = -9;
    bool ok = (ABS(neg_nine) == 9) && (std::abs(neg_nine) == 9);
    return ok ? 0 : 2;
}
