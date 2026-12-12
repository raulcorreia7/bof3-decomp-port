#include "psx/psyq/libgpu.h"

#include "core/math.h"
#include "frontend/host.h"
#include "frontend/tex_upscale.h"
#include "frontend/video_sdl3.h"
#include <SDL3/SDL_hints.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <utility>
#include <vector>

extern "C"
{
    bool InitPlatform(void);
}

#define CHECK(expr) ::psx::test::Check((expr), #expr, __FILE__, __LINE__)

namespace psx::test
{
namespace
{
int s_failures = 0;

constexpr int kCanvasSize = 256;
constexpr int kTexPageX = 512;
constexpr int kTexPageY = 0;
constexpr int kTexPageSize = 256;
constexpr std::uint16_t kStpBit = 0x8000U;
constexpr std::uint16_t kChanMask = 0x1FU;

void Check(bool ok, const char* what, const char* file, int line)
{
    if (!ok)
    {
        std::fprintf(stderr, "%s:%d: FAILED: %s\n", file, line, what);
        ++s_failures;
    }
}

constexpr std::uint16_t Rgb5551(unsigned r5, unsigned g5, unsigned b5, bool stp = false)
{
    constexpr unsigned kShiftG = 5U;
    constexpr unsigned kShiftB = 10U;
    return static_cast<std::uint16_t>((r5 & kChanMask) | ((g5 & kChanMask) << kShiftG) |
                                      ((b5 & kChanMask) << kShiftB) | (stp ? kStpBit : 0U));
}

constexpr std::size_t GridIdx(int x, int y, int stride)
{
    return (static_cast<std::size_t>(y) * static_cast<std::size_t>(stride)) +
           static_cast<std::size_t>(x);
}

alignas(8) std::array<std::uint8_t, 65536> s_prim_pool{};
std::size_t s_prim_pool_used = 0U;

template <typename T> T* AllocPrim()
{
    constexpr std::size_t kAlign = alignof(std::uint64_t);
    s_prim_pool_used = (s_prim_pool_used + (kAlign - 1U)) & ~(kAlign - 1U);
    void* ptr = s_prim_pool.data() + s_prim_pool_used;
    s_prim_pool_used += sizeof(T);
    std::memset(ptr, 0, sizeof(T));
    return static_cast<T*>(ptr);
}

void SubmitPrim(void* prim)
{
    OT_TYPE ot = 0U;
    ClearOTagR(&ot, 1);
    AddPrim(&ot, prim);
    DrawOTag(&ot);
    DrawSync(0);
}

void SubmitRawGp0(std::uint32_t word)
{
    struct RawPkt
    {
        OT_TYPE tag;
        std::uint32_t word;
    };

    RawPkt pkt{};
    pkt.tag = (1ULL << 56U) | PSYQ_OT_TERM_ADDR;
    pkt.word = word;
    DrawOTag(&pkt.tag);
    DrawSync(0);
}

void BeginCanvas(std::uint32_t scale, bool dither = false)
{
    s_prim_pool_used = 0U;
    frontend::SetInternalResolution(scale);
    frontend::SetDitherMode(0);
    frontend::PresentDisplay(true);
    frontend::ResetGpuForSoftReset();

    DRAWENV draw{};
    SetDefDrawEnv(&draw, 0, 0, kCanvasSize, kCanvasSize);
    draw.dtd = dither ? 1U : 0U;
    draw.isbg = 1U;
    PutDrawEnv(&draw);

    DISPENV disp{};
    SetDefDispEnv(&disp, 0, 0, kCanvasSize, kCanvasSize);
    PutDispEnv(&disp);
    SetDispMask(1);
    DrawSync(0);
}

std::vector<std::uint16_t> ReadVram(int x, int y, int w, int h)
{
    std::vector<std::uint16_t> out(static_cast<std::size_t>(w) * static_cast<std::size_t>(h), 0U);
    RECT r{static_cast<std::int16_t>(x), static_cast<std::int16_t>(y), static_cast<std::int16_t>(w),
           static_cast<std::int16_t>(h)};
    StoreImage(&r, reinterpret_cast<std::uint32_t*>(out.data()));
    DrawSync(0);
    return out;
}

void UploadTexPage16(const std::vector<std::uint16_t>& pixels)
{
    RECT r{static_cast<std::int16_t>(kTexPageX), static_cast<std::int16_t>(kTexPageY),
           static_cast<std::int16_t>(kTexPageSize), static_cast<std::int16_t>(kTexPageSize)};
    LoadImage(&r, reinterpret_cast<std::uint32_t*>(const_cast<std::uint16_t*>(pixels.data())));
    DrawSync(0);
}

bool IsChannelRgb555(std::uint16_t px, unsigned primary_shift)
{
    constexpr unsigned kShiftStep = 5U;
    constexpr unsigned kChannelCount = 3U;
    for (unsigned i = 0; i < kChannelCount; ++i)
    {
        const unsigned shift = i * kShiftStep;
        const unsigned val = (px >> shift) & kChanMask;
        if (shift == primary_shift ? val <= 20U : val >= 4U)
        {
            return false;
        }
    }
    return true;
}

bool IsRedRgb555(std::uint16_t px)
{
    return IsChannelRgb555(px, 0U);
}

bool IsGreenRgb555(std::uint16_t px)
{
    return IsChannelRgb555(px, 5U);
}

bool IsBlueRgb555(std::uint16_t px)
{
    return IsChannelRgb555(px, 10U);
}

bool IsRedRgb8(unsigned r, unsigned g, unsigned b)
{
    return r > 180U && g < 32U && b < 32U;
}

bool MatchesTargetRgb8(unsigned r, unsigned g, unsigned b, bool want_blue)
{
    return want_blue ? (b > 180U && r < 32U && g < 32U) : (g > 180U && r < 32U && b < 32U);
}

void EmitFt4(std::int16_t x0, std::int16_t y0, std::int16_t x1, std::int16_t y1, std::int16_t x2,
             std::int16_t y2, std::int16_t x3, std::int16_t y3, std::uint8_t u0, std::uint8_t v0,
             std::uint8_t u1, std::uint8_t v1, std::uint16_t tpage)
{
    auto* p = AllocPrim<POLY_FT4>();
    SetPolyFT4(p);
    SetShadeTex(p, 1);
    p->x0 = x0;
    p->y0 = y0;
    p->x1 = x1;
    p->y1 = y1;
    p->x2 = x2;
    p->y2 = y2;
    p->x3 = x3;
    p->y3 = y3;
    p->u0 = u0;
    p->v0 = v0;
    p->u1 = u1;
    p->v1 = v0;
    p->u2 = u0;
    p->v2 = v1;
    p->u3 = u1;
    p->v3 = v1;
    p->tpage = tpage;
    p->clut = 0;
    SubmitPrim(p);
}

void CheckCapturedNoRedAndHasColor(int x0, int y0, int w, int h, int scale, bool want_blue)
{
    int cw = 0;
    int ch = 0;
    unsigned char* rgb = frontend::AllocCapturedFrame(cw, ch);
    CHECK(rgb != nullptr);
    if (rgb == nullptr)
    {
        return;
    }
    int hits = 0;
    int red_leaks = 0;
    const int sy1 = std::min((y0 + h) * scale, ch);
    const int sx1 = std::min((x0 + w) * scale, cw);
    for (int y = y0 * scale; y < sy1; ++y)
    {
        for (int x = x0 * scale; x < sx1; ++x)
        {
            const std::size_t off = GridIdx(x, y, cw) * 3U;
            red_leaks += IsRedRgb8(rgb[off], rgb[off + 1U], rgb[off + 2U]) ? 1 : 0;
            hits += MatchesTargetRgb8(rgb[off], rgb[off + 1U], rgb[off + 2U], want_blue) ? 1 : 0;
        }
    }
    std::free(rgb);
    CHECK(red_leaks == 0);
    CHECK(hits > 0);
}

void TestPolygonCornerSampling()
{
    std::vector<std::uint16_t> tex(static_cast<std::size_t>(kTexPageSize) *
                                       static_cast<std::size_t>(kTexPageSize),
                                   Rgb5551(31U, 0U, 0U));
    for (int y = 32; y < 64; ++y)
    {
        for (int x = 32; x < 64; ++x)
        {
            tex[GridIdx(x, y, kTexPageSize)] = Rgb5551(0U, 31U, 0U);
        }
    }
    const std::uint16_t tpage = GetTPage(2, 0, kTexPageX, kTexPageY);
    const std::array<int, 7> shears = {-24, -12, -1, 0, 1, 12, 24};
    for (const std::uint32_t scale : {1U, 4U})
    {
        for (const int shear : shears)
        {
            BeginCanvas(scale);
            UploadTexPage16(tex);
            const auto bx = static_cast<std::int16_t>(64);
            const auto by = static_cast<std::int16_t>(64);
            const auto s = static_cast<std::int16_t>(shear);
            EmitFt4(bx, by, static_cast<std::int16_t>(bx + 32), by,
                    static_cast<std::int16_t>(bx + s), static_cast<std::int16_t>(by + 32),
                    static_cast<std::int16_t>(bx + 32 + s), static_cast<std::int16_t>(by + 32), 32U,
                    32U, 63U, 63U, tpage);
            EmitFt4(static_cast<std::int16_t>(bx + 80), by, static_cast<std::int16_t>(bx + 112),
                    static_cast<std::int16_t>(by + s), static_cast<std::int16_t>(bx + 80),
                    static_cast<std::int16_t>(by + 32), static_cast<std::int16_t>(bx + 112),
                    static_cast<std::int16_t>(by + 32 + s), 32U, 32U, 63U, 63U, tpage);
            CheckCapturedNoRedAndHasColor(0, 0, kCanvasSize, kCanvasSize, static_cast<int>(scale),
                                          false);
        }
    }
}

void CheckVramRectColor(int x0, int y0, int w, int h, bool want_blue)
{
    const auto fb = ReadVram(x0, y0, w, h);
    int hits = 0;
    int red_leaks = 0;
    for (const std::uint16_t px : fb)
    {
        red_leaks += IsRedRgb555(px) ? 1 : 0;
        hits += ((want_blue && IsBlueRgb555(px)) || (!want_blue && IsGreenRgb555(px))) ? 1 : 0;
    }
    CHECK(red_leaks == 0);
    CHECK(hits == w * h);
}

std::vector<std::uint16_t> BuildWrapTestTexture()
{
    std::vector<std::uint16_t> tex(static_cast<std::size_t>(kTexPageSize) *
                                       static_cast<std::size_t>(kTexPageSize),
                                   Rgb5551(31U, 0U, 0U));
    for (int y = 0; y < 16; ++y)
    {
        for (int x = 0; x < 16; ++x)
        {
            tex[GridIdx(x, y, kTexPageSize)] = Rgb5551(0U, 31U, 0U);
        }
        for (int x = 224; x < 256; ++x)
        {
            tex[GridIdx(x, y, kTexPageSize)] = Rgb5551(0U, 0U, 31U);
        }
    }
    return tex;
}

void TestBof3SpriteAndWindowWrap()
{
    const auto tex = BuildWrapTestTexture();
    const std::uint16_t tpage = GetTPage(2, 0, kTexPageX, kTexPageY);
    for (const std::uint32_t scale : {1U, 4U})
    {
        BeginCanvas(scale);
        UploadTexPage16(tex);
        EmitFt4(16, 16, 32, 16, 16, 32, 32, 32, 0U, 0U, 16U, 16U, tpage);
        EmitFt4(48, 16, 64, 16, 48, 32, 64, 32, 15U, 0U, 255U, 16U, tpage);
        EmitFt4(80, 16, 96, 16, 80, 32, 96, 32, 0U, 15U, 16U, 255U, tpage);
        EmitFt4(112, 16, 128, 16, 112, 32, 128, 32, 15U, 15U, 255U, 255U, tpage);
        EmitFt4(16, 48, 160, 48, 16, 64, 160, 64, 15U, 0U, 255U, 16U, tpage);
        EmitFt4(16, 80, 48, 80, 16, 96, 48, 96, 224U, 0U, 0U, 16U, tpage);

        CheckVramRectColor(16, 16, 16, 16, false);
        CheckVramRectColor(48, 16, 16, 16, false);
        CheckVramRectColor(80, 16, 16, 16, false);
        CheckVramRectColor(112, 16, 16, 16, false);
        CheckVramRectColor(16, 48, 132, 16, false);
        CheckVramRectColor(16, 80, 32, 16, true);

        const int s = static_cast<int>(scale);
        CheckCapturedNoRedAndHasColor(16, 16, 112, 16, s, false);
        CheckCapturedNoRedAndHasColor(16, 48, 144, 16, s, false);
        CheckCapturedNoRedAndHasColor(16, 80, 32, 16, s, true);

        EmitFt4(16, 120, 80, 120, 16, 136, 80, 136, 0U, 0U, 255U, 16U, tpage);
        const auto full_page = ReadVram(16, 120, 64, 16);
        const auto red_count = std::ranges::count_if(full_page, IsRedRgb555);
        CHECK(red_count > 500);
    }
}

std::vector<std::uint16_t> BuildColumnTexture()
{
    std::vector<std::uint16_t> tex(static_cast<std::size_t>(kTexPageSize) *
                                   static_cast<std::size_t>(kTexPageSize));
    for (int y = 0; y < kTexPageSize; ++y)
    {
        for (int x = 0; x < kTexPageSize; ++x)
        {
            tex[GridIdx(x, y, kTexPageSize)] =
                Rgb5551(static_cast<unsigned>(x) & kChanMask, static_cast<unsigned>(x) >> 5U, 1U);
        }
    }
    return tex;
}

std::vector<int> CapturedColumnRow(int y, int scale, int pixels)
{
    std::vector<int> columns;
    int cw = 0;
    int ch = 0;
    unsigned char* rgb = frontend::AllocCapturedFrame(cw, ch);
    CHECK(rgb != nullptr);
    if (rgb == nullptr)
    {
        return columns;
    }
    for (int x = 0; x < pixels * scale; ++x)
    {
        const std::size_t off = GridIdx(x, (y * scale) + (scale / 2), cw) * 3U;
        columns.push_back((rgb[off] >> 3U) | ((rgb[off + 1U] >> 3U) << 5U));
    }
    std::free(rgb);
    return columns;
}

void TestPolygonRoundsUvToNearest()
{
    const auto tex = BuildColumnTexture();
    const std::uint16_t tpage = GetTPage(2, 0, kTexPageX, kTexPageY);
    for (const std::uint32_t scale : {1U, 4U})
    {
        const int s = static_cast<int>(scale);
        BeginCanvas(scale);
        UploadTexPage16(tex);
        EmitFt4(0, 0, 34, 0, 0, 32, 34, 32, 135U, 0U, 103U, 31U, tpage);
        auto row = CapturedColumnRow(10, s, 34);
        CHECK(!row.empty());
        if (!row.empty())
        {
            CHECK(std::ranges::count(row, 103) == 0);
            CHECK(row.front() == 135);
            CHECK(row.back() == 104);
        }

        BeginCanvas(scale);
        UploadTexPage16(tex);
        EmitFt4(0, 0, 40, 0, 0, 32, 40, 32, 0U, 0U, 16U, 31U, tpage);
        row = CapturedColumnRow(10, s, 40);
        CHECK(!row.empty());
        if (!row.empty())
        {
            CHECK(row.front() == 0);
            CHECK(row.back() == 16);
        }
    }
}

void EmitTile(std::int16_t x, std::int16_t y, std::int16_t w, std::int16_t h, std::uint8_t r,
              std::uint8_t g, std::uint8_t b)
{
    auto* t = AllocPrim<TILE>();
    SetTile(t);
    t->r0 = r;
    t->g0 = g;
    t->b0 = b;
    t->x0 = x;
    t->y0 = y;
    t->w = w;
    t->h = h;
    SubmitPrim(t);
}

bool BlockHasDitherVariance(int x0, int y0, int w, int h)
{
    const auto fb = ReadVram(x0, y0, w, h);
    const std::uint16_t first = fb[0];
    return std::ranges::any_of(fb, [first](std::uint16_t px) { return px != first; });
}

template <typename Poly> void SetQuadBox(Poly* p, std::int16_t x0)
{
    p->x0 = x0;
    p->y0 = 0;
    p->x1 = static_cast<std::int16_t>(x0 + 16);
    p->y1 = 0;
    p->x2 = x0;
    p->y2 = 16;
    p->x3 = static_cast<std::int16_t>(x0 + 16);
    p->y3 = 16;
}

template <typename Poly> void SetQuadUv(Poly* p, std::uint16_t tpage)
{
    p->u0 = 0U;
    p->v0 = 0U;
    p->u1 = 16U;
    p->v1 = 0U;
    p->u2 = 0U;
    p->v2 = 16U;
    p->u3 = 16U;
    p->v3 = 16U;
    p->tpage = tpage;
}

void TestPolygonDithering(std::uint8_t mid, std::uint16_t tpage)
{
    auto* pg4 = AllocPrim<POLY_G4>();
    SetPolyG4(pg4);
    pg4->r0 = pg4->r1 = pg4->r2 = pg4->r3 = mid;
    pg4->g0 = pg4->g1 = pg4->g2 = pg4->g3 = mid;
    pg4->b0 = pg4->b1 = pg4->b2 = pg4->b3 = mid;
    SetQuadBox(pg4, 0);
    SubmitPrim(pg4);
    CHECK(BlockHasDitherVariance(2, 2, 8, 8));

    auto* pf4 = AllocPrim<POLY_F4>();
    SetPolyF4(pf4);
    pf4->r0 = pf4->g0 = pf4->b0 = mid;
    SetQuadBox(pf4, 24);
    SubmitPrim(pf4);
    CHECK(!BlockHasDitherVariance(26, 2, 8, 8));

    auto* ft4_mod = AllocPrim<POLY_FT4>();
    SetPolyFT4(ft4_mod);
    SetShadeTex(ft4_mod, 0);
    ft4_mod->r0 = ft4_mod->g0 = ft4_mod->b0 = mid;
    SetQuadBox(ft4_mod, 48);
    SetQuadUv(ft4_mod, tpage);
    SubmitPrim(ft4_mod);
    CHECK(BlockHasDitherVariance(50, 2, 8, 8));

    auto* ft4_raw = AllocPrim<POLY_FT4>();
    SetPolyFT4(ft4_raw);
    SetShadeTex(ft4_raw, 1);
    ft4_raw->r0 = ft4_raw->g0 = ft4_raw->b0 = mid;
    SetQuadBox(ft4_raw, 72);
    SetQuadUv(ft4_raw, tpage);
    SubmitPrim(ft4_raw);
    CHECK(!BlockHasDitherVariance(74, 2, 8, 8));

    auto* gt4_raw = AllocPrim<POLY_GT4>();
    SetPolyGT4(gt4_raw);
    SetShadeTex(gt4_raw, 1);
    gt4_raw->r0 = gt4_raw->r1 = gt4_raw->r2 = gt4_raw->r3 = mid;
    gt4_raw->g0 = gt4_raw->g1 = gt4_raw->g2 = gt4_raw->g3 = mid;
    gt4_raw->b0 = gt4_raw->b1 = gt4_raw->b2 = gt4_raw->b3 = mid;
    SetQuadBox(gt4_raw, 96);
    SetQuadUv(gt4_raw, tpage);
    SubmitPrim(gt4_raw);
    CHECK(!BlockHasDitherVariance(98, 2, 8, 8));
}

void TestLineAndSpriteDithering(std::uint8_t mid, std::uint16_t tpage)
{
    auto* lf2 = AllocPrim<LINE_F2>();
    SetLineF2(lf2);
    lf2->r0 = lf2->g0 = lf2->b0 = mid;
    lf2->x0 = 0;
    lf2->y0 = 24;
    lf2->x1 = 15;
    lf2->y1 = 24;
    SubmitPrim(lf2);
    CHECK(BlockHasDitherVariance(0, 24, 16, 1));

    auto* lg2 = AllocPrim<LINE_G2>();
    SetLineG2(lg2);
    lg2->r0 = lg2->r1 = lg2->g0 = lg2->g1 = lg2->b0 = lg2->b1 = mid;
    lg2->x0 = 24;
    lg2->y0 = 24;
    lg2->x1 = 39;
    lg2->y1 = 24;
    SubmitPrim(lg2);
    CHECK(BlockHasDitherVariance(24, 24, 16, 1));

    EmitTile(0, 32, 16, 16, mid, mid, mid);
    CHECK(!BlockHasDitherVariance(2, 34, 8, 8));

    auto* dm = AllocPrim<DR_MODE>();
    SetDrawMode(dm, 0, 1, tpage, nullptr);
    SubmitPrim(dm);

    auto* sprt = AllocPrim<SPRT>();
    SetSprt(sprt);
    SetShadeTex(sprt, 0);
    sprt->r0 = sprt->g0 = sprt->b0 = mid;
    sprt->x0 = 24;
    sprt->y0 = 32;
    sprt->w = 16;
    sprt->h = 16;
    sprt->u0 = 0U;
    sprt->v0 = 0U;
    SubmitPrim(sprt);
    CHECK(!BlockHasDitherVariance(26, 34, 8, 8));
}

void TestDitheringRules()
{
    BeginCanvas(1U, true);
    std::vector<std::uint16_t> tex(static_cast<std::size_t>(kTexPageSize) *
                                       static_cast<std::size_t>(kTexPageSize),
                                   Rgb5551(31U, 31U, 31U));
    UploadTexPage16(tex);
    const std::uint16_t tpage = GetTPage(2, 0, kTexPageX, kTexPageY);
    constexpr std::uint8_t kMid = 15U;
    TestPolygonDithering(kMid, tpage);
    TestLineAndSpriteDithering(kMid, tpage);
}

void TestMoveImageOverlapAndSetDrawEnv()
{
    BeginCanvas(1U);
    std::array<std::uint16_t, 16> seed_row{};
    seed_row.fill(Rgb5551(0U, 31U, 31U));
    RECT seed_rect{16, 16, 16, 1};
    LoadImage(&seed_rect, reinterpret_cast<std::uint32_t*>(seed_row.data()));
    DrawSync(0);

    RECT move_rect{16, 16, 16, 7};
    MoveImage(&move_rect, 16, 17);
    DrawSync(0);

    const auto moved = ReadVram(16, 16, 16, 8);
    const std::uint16_t cyan = Rgb5551(0U, 31U, 31U);
    for (const std::uint16_t px : moved)
    {
        CHECK((px & ~kStpBit) == cyan);
    }

    DRAWENV sub_env{};
    SetDefDrawEnv(&sub_env, 64, 64, 16, 16);
    sub_env.isbg = 1U;
    sub_env.r0 = 0U;
    sub_env.g0 = 248U;
    sub_env.b0 = 0U;
    auto* dr_env = AllocPrim<DR_ENV>();
    SetDrawEnv(dr_env, &sub_env);
    SubmitPrim(dr_env);

    CheckVramRectColor(64, 64, 16, 16, false);
    const auto outside = ReadVram(63, 64, 1, 1);
    CHECK(!IsGreenRgb555(outside[0]));
}

constexpr int kRuleCanvas = 64;
constexpr int kClut4Y = 256;
constexpr int kClut8Y = 257;
constexpr std::array<std::array<int, 4>, 4> kPs1Dither = {{
    {-4, 0, -3, 1},
    {2, -2, 3, -1},
    {-3, 1, -4, 0},
    {3, -1, 2, -2},
}};

std::uint16_t Color8To5(unsigned c8)
{
    return static_cast<std::uint16_t>((c8 * 31U + 127U) / 255U);
}

std::uint16_t PackRgb555(unsigned r8, unsigned g8, unsigned b8)
{
    return Rgb5551(Color8To5(r8), Color8To5(g8), Color8To5(b8), false);
}

struct RefVertex
{
    int x = 0;
    int y = 0;
    int u = 0;
    int v = 0;
    std::uint8_t r = 0;
    std::uint8_t g = 0;
    std::uint8_t b = 0;
};

struct ShadeSpec
{
    int px = 0;
    int py = 0;
    std::uint8_t r = 0;
    std::uint8_t g = 0;
    std::uint8_t b = 0;
    bool textured = false;
    bool shade = true;
    bool semi = false;
    bool dither_prim = false;
    int u = 0;
    int v = 0;
};

struct RefGpu
{
    int scale = 1;
    std::vector<std::uint16_t> fb;
    std::vector<std::uint16_t> tex;
    std::array<std::uint16_t, 256> clut{};
    int clip_x0 = 0;
    int clip_y0 = 0;
    int clip_x1 = kRuleCanvas - 1;
    int clip_y1 = kRuleCanvas - 1;
    int off_x = 0;
    int off_y = 0;
    int tw_mask_x = 0xFF;
    int tw_mask_y = 0xFF;
    int tw_off_x = 0;
    int tw_off_y = 0;
    bool set_mask = false;
    bool check_mask = false;
    bool dither = false;
    bool flip_x = false;
    bool flip_y = false;
    int abr = 0;
    int tp = 2;

    explicit RefGpu(int s)
        : scale(s),
          fb(static_cast<std::size_t>(kRuleCanvas * s) * static_cast<std::size_t>(kRuleCanvas * s),
             0U),
          tex(static_cast<std::size_t>(kTexPageSize) * static_cast<std::size_t>(kTexPageSize), 0U)
    {
    }

    [[nodiscard]] std::uint16_t FetchTexel(int u, int v) const
    {
        const int tu = ((u & 0xFF) & tw_mask_x) | tw_off_x;
        const int tv = ((v & 0xFF) & tw_mask_y) | tw_off_y;
        if (tp >= 2)
        {
            return tex[GridIdx(tu, tv, kTexPageSize)];
        }
        if (tp == 1)
        {
            const std::uint16_t word = tex[GridIdx(tu >> 1, tv, kTexPageSize)];
            return clut[(word >> ((tu & 1) * 8)) & 0xFFU];
        }
        const std::uint16_t word = tex[GridIdx(tu >> 2, tv, kTexPageSize)];
        return clut[(word >> ((tu & 3) * 4)) & 0xFU];
    }

    static int BlendChan(int bg, int fg, int mode)
    {
        if (mode == 0)
        {
            return (bg + fg) >> 1;
        }
        if (mode == 1)
        {
            return std::min(31, bg + fg);
        }
        if (mode == 2)
        {
            return std::max(0, bg - fg);
        }
        return std::min(31, bg + (fg >> 2));
    }

    [[nodiscard]] bool InClip(int px, int py) const
    {
        const int limit = kRuleCanvas * scale;
        return clip_x1 >= clip_x0 && clip_y1 >= clip_y0 && px >= clip_x0 * scale &&
               px < (clip_x1 + 1) * scale && py >= clip_y0 * scale && py < (clip_y1 + 1) * scale &&
               px >= 0 && px < limit && py >= 0 && py < limit;
    }

    bool ShadeTexel(const ShadeSpec& s, std::array<int, 3>& rgb8, bool& tex_stp) const
    {
        if (!s.textured)
        {
            return true;
        }
        const std::uint16_t tx = FetchTexel(s.u, s.v);
        if (tx == 0U)
        {
            return false;
        }
        tex_stp = (tx & kStpBit) != 0U;
        const std::array<int, 3> t5 = {static_cast<int>(tx & kChanMask),
                                       static_cast<int>((tx >> 5U) & kChanMask),
                                       static_cast<int>((tx >> 10U) & kChanMask)};
        for (std::size_t c = 0; c < 3U; ++c)
        {
            rgb8[c] = s.shade ? std::min((t5[c] * rgb8[c]) >> 4, 255) : (t5[c] << 3);
        }
        return true;
    }

    void ApplyDither(const ShadeSpec& s, std::array<int, 3>& rgb8) const
    {
        if (!dither || !s.dither_prim)
        {
            return;
        }
        const int d = kPs1Dither[(s.py / scale) & 3][(s.px / scale) & 3];
        for (int& c : rgb8)
        {
            c = core::Clamp(c + d, 0, 255);
        }
    }

    void PlotPixel(const ShadeSpec& s)
    {
        if (!InClip(s.px, s.py))
        {
            return;
        }
        std::array<int, 3> rgb8 = {s.r, s.g, s.b};
        bool tex_stp = false;
        if (!ShadeTexel(s, rgb8, tex_stp))
        {
            return;
        }
        ApplyDither(s, rgb8);
        std::array<int, 3> c5 = {rgb8[0] >> 3, rgb8[1] >> 3, rgb8[2] >> 3};
        const std::size_t idx = GridIdx(s.px, s.py, kRuleCanvas * scale);
        const std::uint16_t dst = fb[idx];
        if (check_mask && (dst & kStpBit) != 0U)
        {
            return;
        }
        if (s.semi && (!s.textured || tex_stp))
        {
            const std::array<int, 3> b5 = {static_cast<int>(dst & kChanMask),
                                           static_cast<int>((dst >> 5U) & kChanMask),
                                           static_cast<int>((dst >> 10U) & kChanMask)};
            for (std::size_t c = 0; c < 3U; ++c)
            {
                c5[c] = BlendChan(b5[c], c5[c], abr);
            }
        }
        fb[idx] = Rgb5551(static_cast<unsigned>(c5[0]), static_cast<unsigned>(c5[1]),
                          static_cast<unsigned>(c5[2]), set_mask || tex_stp);
    }

    static bool InsideEdge(int edge, bool top_left) { return edge > 0 || (edge == 0 && top_left); }

    static bool IsTopLeftEdge(int ax, int ay, int bx, int by)
    {
        return by < ay || (by == ay && bx > ax);
    }

    static int FloorDiv(std::int64_t num, std::int64_t den)
    {
        const std::int64_t q = num / den;
        const std::int64_t r = num % den;
        return static_cast<int>((r < 0) ? (q - 1) : q);
    }

    static std::pair<int, int> InterpUvExact(const RefVertex& v0, const RefVertex& v1,
                                             const RefVertex& v2, int px, int py, int off_x,
                                             int off_y, int scale, std::int64_t area1)
    {
        const std::int64_t s2 = static_cast<std::int64_t>(scale) * 2;
        const std::int64_t sx2 = (static_cast<std::int64_t>(px) * 2) + 1 - scale - (s2 * off_x);
        const std::int64_t sy2 = (static_cast<std::int64_t>(py) * 2) + 1 - scale - (s2 * off_y);
        const std::int64_t den = area1 * s2;
        const std::int64_t w0 =
            ((v2.x - v1.x) * (sy2 - (v1.y * s2))) - ((v2.y - v1.y) * (sx2 - (v1.x * s2)));
        const std::int64_t w1 =
            ((v0.x - v2.x) * (sy2 - (v2.y * s2))) - ((v0.y - v2.y) * (sx2 - (v2.x * s2)));
        const std::int64_t w2 = den - w0 - w1;
        const std::int64_t u_num = (w0 * v0.u) + (w1 * v1.u) + (w2 * v2.u);
        const std::int64_t v_num = (w0 * v0.v) + (w1 * v1.v) + (w2 * v2.v);
        return {FloorDiv((u_num * 2) + den, den * 2), FloorDiv((v_num * 2) + den, den * 2)};
    }

    void ShadeTriPixel(const RefVertex& v0, const RefVertex& v1, const RefVertex& v2, int px,
                       int py, std::int64_t area1, bool textured, bool shade, bool semi,
                       bool dither_prim)
    {
        ShadeSpec sp{};
        sp.px = px;
        sp.py = py;
        sp.r = v0.r;
        sp.g = v0.g;
        sp.b = v0.b;
        sp.textured = textured;
        sp.shade = shade;
        sp.semi = semi;
        sp.dither_prim = dither_prim;
        if (textured)
        {
            const auto [u, v] = InterpUvExact(v0, v1, v2, px, py, off_x, off_y, scale, area1);
            sp.u = u;
            sp.v = v;
        }
        PlotPixel(sp);
    }

    void DrawTri(RefVertex v0, RefVertex v1, RefVertex v2, bool textured, bool shade, bool semi,
                 bool dither_prim)
    {
        int ax = (v0.x + off_x) * scale;
        int ay = (v0.y + off_y) * scale;
        int bx = (v1.x + off_x) * scale;
        int by = (v1.y + off_y) * scale;
        int cx = (v2.x + off_x) * scale;
        int cy = (v2.y + off_y) * scale;
        const int area = ((bx - ax) * (cy - ay)) - ((by - ay) * (cx - ax));
        if (area == 0)
        {
            return;
        }
        if (area < 0)
        {
            std::swap(v1, v2);
            std::swap(bx, cx);
            std::swap(by, cy);
        }
        const bool tl_ab = IsTopLeftEdge(ax, ay, bx, by);
        const bool tl_bc = IsTopLeftEdge(bx, by, cx, cy);
        const bool tl_ca = IsTopLeftEdge(cx, cy, ax, ay);
        const std::int64_t area1 = (static_cast<std::int64_t>(v1.x - v0.x) * (v2.y - v0.y)) -
                                   (static_cast<std::int64_t>(v1.y - v0.y) * (v2.x - v0.x));
        const int limit = kRuleCanvas * scale;
        const int y_lo = std::max(0, std::min({ay, by, cy}));
        const int y_hi = std::min(limit - 1, std::max({ay, by, cy}));
        const int x_lo = std::max(0, std::min({ax, bx, cx}));
        const int x_hi = std::min(limit - 1, std::max({ax, bx, cx}));
        for (int py = y_lo; py <= y_hi; ++py)
        {
            for (int px = x_lo; px <= x_hi; ++px)
            {
                const int e_ab = ((bx - ax) * (py - ay)) - ((by - ay) * (px - ax));
                const int e_bc = ((cx - bx) * (py - by)) - ((cy - by) * (px - bx));
                const int e_ca = ((ax - cx) * (py - cy)) - ((ay - cy) * (px - cx));
                if (InsideEdge(e_ab, tl_ab) && InsideEdge(e_bc, tl_bc) && InsideEdge(e_ca, tl_ca))
                {
                    ShadeTriPixel(v0, v1, v2, px, py, area1, textured, shade, semi, dither_prim);
                }
            }
        }
    }

    void DrawRect(int rx, int ry, int rw, int rh, int tu, int tv, std::uint8_t r, std::uint8_t g,
                  std::uint8_t b, bool textured, bool shade, bool semi)
    {
        const int limit = kRuleCanvas * scale;
        const int x0 = std::max(0, (rx + off_x) * scale);
        const int y0 = std::max(0, (ry + off_y) * scale);
        const int x1 = std::min(limit, (rx + off_x + rw) * scale);
        const int y1 = std::min(limit, (ry + off_y + rh) * scale);
        for (int py = y0; py < y1; ++py)
        {
            const int dy = (py / scale) - (ry + off_y);
            for (int px = x0; px < x1; ++px)
            {
                const int dx = (px / scale) - (rx + off_x);
                ShadeSpec sp{};
                sp.px = px;
                sp.py = py;
                sp.r = r;
                sp.g = g;
                sp.b = b;
                sp.textured = textured;
                sp.shade = shade;
                sp.semi = semi;
                sp.u = flip_x ? (tu - dx) : (tu + dx);
                sp.v = flip_y ? (tv - dy) : (tv + dy);
                PlotPixel(sp);
            }
        }
    }

    void FillPs1Pixel(int x1, int y1, std::uint8_t r, std::uint8_t g, std::uint8_t b, bool semi)
    {
        for (int sy = 0; sy < scale; ++sy)
        {
            for (int sx = 0; sx < scale; ++sx)
            {
                ShadeSpec sp{};
                sp.px = (x1 * scale) + sx;
                sp.py = (y1 * scale) + sy;
                sp.r = r;
                sp.g = g;
                sp.b = b;
                sp.semi = semi;
                sp.dither_prim = true;
                PlotPixel(sp);
            }
        }
    }

    void DrawLine(int lx0, int ly0, int lx1, int ly1, std::uint8_t r, std::uint8_t g,
                  std::uint8_t b, bool semi)
    {
        const int x0 = lx0 + off_x;
        const int y0 = ly0 + off_y;
        const int x1 = lx1 + off_x;
        const int y1 = ly1 + off_y;
        const int dx = x1 - x0;
        const int dy = y1 - y0;
        const int steps = std::max(std::abs(dx), std::abs(dy));
        if (steps == 0)
        {
            FillPs1Pixel(x0, y0, r, g, b, semi);
            return;
        }
        const std::int64_t step_x = (static_cast<std::int64_t>(dx) << 32) / steps;
        const std::int64_t step_y = (static_cast<std::int64_t>(dy) << 32) / steps;
        std::int64_t cx = (static_cast<std::int64_t>(x0) << 32) + 0x80000000LL - (dx < 0 ? 1 : 0);
        std::int64_t cy = (static_cast<std::int64_t>(y0) << 32) + 0x80000000LL - (dy < 0 ? 1 : 0);
        for (int i = 0; i <= steps; ++i)
        {
            FillPs1Pixel(static_cast<int>(cx >> 32), static_cast<int>(cy >> 32), r, g, b, semi);
            cx += step_x;
            cy += step_y;
        }
    }
};

std::vector<std::uint16_t> BuildUniqueTex15()
{
    std::vector<std::uint16_t> tex(static_cast<std::size_t>(kTexPageSize) *
                                   static_cast<std::size_t>(kTexPageSize));
    for (int y = 0; y < kTexPageSize; ++y)
    {
        for (int x = 0; x < kTexPageSize; ++x)
        {
            const unsigned r5 = static_cast<unsigned>(x) & kChanMask;
            const unsigned g5 = static_cast<unsigned>(y) & kChanMask;
            const unsigned b5 = 1U + ((static_cast<unsigned>(x) >> 5U) & 7U);
            tex[GridIdx(x, y, kTexPageSize)] = Rgb5551(r5, g5, b5, false);
        }
    }
    return tex;
}

void SyncDrawMode(RefGpu& ref, int tp, int abr, bool dither, bool flip_x, bool flip_y)
{
    ref.tp = tp;
    ref.abr = abr;
    ref.dither = dither;
    ref.flip_x = flip_x;
    ref.flip_y = flip_y;
    const std::uint32_t tpage = GetTPage(tp, abr, kTexPageX, kTexPageY);
    const std::uint32_t word = 0xE1000000U | (tpage & 0x1FFU) | (dither ? 0x0200U : 0U) |
                               (flip_x ? 0x1000U : 0U) | (flip_y ? 0x2000U : 0U);
    SubmitRawGp0(word);
}

void SyncMaskBits(RefGpu& ref, bool set_mask, bool check_mask)
{
    ref.set_mask = set_mask;
    ref.check_mask = check_mask;
    SubmitRawGp0(0xE6000000U | (set_mask ? 1U : 0U) | (check_mask ? 2U : 0U));
}

void SyncClip(RefGpu& ref, int x0, int y0, int x1, int y1)
{
    ref.clip_x0 = x0;
    ref.clip_y0 = y0;
    ref.clip_x1 = x1;
    ref.clip_y1 = y1;
    SubmitRawGp0(0xE3000000U | (static_cast<std::uint32_t>(y0 & 0x3FF) << 10U) |
                 static_cast<std::uint32_t>(x0 & 0x3FF));
    SubmitRawGp0(0xE4000000U | (static_cast<std::uint32_t>(y1 & 0x3FF) << 10U) |
                 static_cast<std::uint32_t>(x1 & 0x3FF));
}

void SyncOffset(RefGpu& ref, int ox, int oy)
{
    ref.off_x = ox;
    ref.off_y = oy;
    SubmitRawGp0(0xE5000000U | (static_cast<std::uint32_t>(oy & 0x7FF) << 11U) |
                 static_cast<std::uint32_t>(ox & 0x7FF));
}

void EmitAndRefTile(RefGpu& ref, int x, int y, int w, int h, std::uint8_t r, std::uint8_t g,
                    std::uint8_t b, bool semi = false)
{
    auto* t = AllocPrim<TILE>();
    SetTile(t);
    SetSemiTrans(t, semi ? 1 : 0);
    t->r0 = r;
    t->g0 = g;
    t->b0 = b;
    t->x0 = static_cast<std::int16_t>(x);
    t->y0 = static_cast<std::int16_t>(y);
    t->w = static_cast<std::int16_t>(w);
    t->h = static_cast<std::int16_t>(h);
    SubmitPrim(t);
    ref.DrawRect(x, y, w, h, 0, 0, r, g, b, false, true, semi);
}

void EmitAndRefSprt(RefGpu& ref, int x, int y, int w, int h, int u, int v, std::uint16_t clut,
                    bool shade, bool semi, std::uint8_t r = 128U, std::uint8_t g = 128U,
                    std::uint8_t b = 128U)
{
    auto* s = AllocPrim<SPRT>();
    SetSprt(s);
    SetShadeTex(s, shade ? 0 : 1);
    SetSemiTrans(s, semi ? 1 : 0);
    s->r0 = r;
    s->g0 = g;
    s->b0 = b;
    s->x0 = static_cast<std::int16_t>(x);
    s->y0 = static_cast<std::int16_t>(y);
    s->w = static_cast<std::int16_t>(w);
    s->h = static_cast<std::int16_t>(h);
    s->u0 = static_cast<std::uint8_t>(u);
    s->v0 = static_cast<std::uint8_t>(v);
    s->clut = clut;
    SubmitPrim(s);
    ref.DrawRect(x, y, w, h, u, v, r, g, b, true, shade, semi);
}

void EmitAndRefLine(RefGpu& ref, int x0, int y0, int x1, int y1, std::uint8_t r, std::uint8_t g,
                    std::uint8_t b, bool semi = false)
{
    auto* l = AllocPrim<LINE_F2>();
    SetLineF2(l);
    SetSemiTrans(l, semi ? 1 : 0);
    l->r0 = r;
    l->g0 = g;
    l->b0 = b;
    l->x0 = static_cast<std::int16_t>(x0);
    l->y0 = static_cast<std::int16_t>(y0);
    l->x1 = static_cast<std::int16_t>(x1);
    l->y1 = static_cast<std::int16_t>(y1);
    SubmitPrim(l);
    ref.DrawLine(x0, y0, x1, y1, r, g, b, semi);
}

void EmitAndRefPolyF3(RefGpu& ref, RefVertex v0, RefVertex v1, RefVertex v2)
{
    auto* p = AllocPrim<POLY_F3>();
    SetPolyF3(p);
    p->r0 = v0.r;
    p->g0 = v0.g;
    p->b0 = v0.b;
    p->x0 = static_cast<std::int16_t>(v0.x);
    p->y0 = static_cast<std::int16_t>(v0.y);
    p->x1 = static_cast<std::int16_t>(v1.x);
    p->y1 = static_cast<std::int16_t>(v1.y);
    p->x2 = static_cast<std::int16_t>(v2.x);
    p->y2 = static_cast<std::int16_t>(v2.y);
    SubmitPrim(p);
    ref.DrawTri(v0, v1, v2, false, true, false, false);
}

void EmitAndRefPolyFt4(RefGpu& ref, std::array<RefVertex, 4> v, std::uint16_t tpage,
                       std::uint16_t clut, bool shade, bool semi)
{
    auto* p = AllocPrim<POLY_FT4>();
    SetPolyFT4(p);
    SetShadeTex(p, shade ? 0 : 1);
    SetSemiTrans(p, semi ? 1 : 0);
    p->r0 = v[0].r;
    p->g0 = v[0].g;
    p->b0 = v[0].b;
    p->x0 = static_cast<std::int16_t>(v[0].x);
    p->y0 = static_cast<std::int16_t>(v[0].y);
    p->u0 = static_cast<std::uint8_t>(v[0].u);
    p->v0 = static_cast<std::uint8_t>(v[0].v);
    p->x1 = static_cast<std::int16_t>(v[1].x);
    p->y1 = static_cast<std::int16_t>(v[1].y);
    p->u1 = static_cast<std::uint8_t>(v[1].u);
    p->v1 = static_cast<std::uint8_t>(v[1].v);
    p->x2 = static_cast<std::int16_t>(v[2].x);
    p->y2 = static_cast<std::int16_t>(v[2].y);
    p->u2 = static_cast<std::uint8_t>(v[2].u);
    p->v2 = static_cast<std::uint8_t>(v[2].v);
    p->x3 = static_cast<std::int16_t>(v[3].x);
    p->y3 = static_cast<std::int16_t>(v[3].y);
    p->u3 = static_cast<std::uint8_t>(v[3].u);
    p->v3 = static_cast<std::uint8_t>(v[3].v);
    p->tpage = tpage;
    p->clut = clut;
    SubmitPrim(p);
    ref.DrawTri(v[0], v[1], v[2], true, shade, semi, shade);
    ref.DrawTri(v[1], v[3], v[2], true, shade, semi, shade);
}

void RowPolyFlatAndTex(RefGpu& ref)
{
    ref.tex = BuildUniqueTex15();
    UploadTexPage16(ref.tex);
    SyncDrawMode(ref, 2, 0, false, false, false);

    EmitAndRefPolyF3(ref, {.x = 4, .y = 4, .r = 240U, .g = 32U, .b = 16U},
                     {.x = 20, .y = 4, .r = 240U, .g = 32U, .b = 16U},
                     {.x = 4, .y = 20, .r = 240U, .g = 32U, .b = 16U});
    EmitAndRefPolyF3(ref, {.x = 20, .y = 4, .r = 16U, .g = 224U, .b = 48U},
                     {.x = 20, .y = 20, .r = 16U, .g = 224U, .b = 48U},
                     {.x = 4, .y = 20, .r = 16U, .g = 224U, .b = 48U});

    const std::uint16_t tpage = GetTPage(2, 0, kTexPageX, kTexPageY);
    const std::array<RefVertex, 4> q = {{
        {.x = 28, .y = 4, .u = 18, .v = 2, .r = 128U, .g = 128U, .b = 128U},
        {.x = 54, .y = 4, .u = 4, .v = 2, .r = 128U, .g = 128U, .b = 128U},
        {.x = 28, .y = 24, .u = 18, .v = 18, .r = 128U, .g = 128U, .b = 128U},
        {.x = 54, .y = 24, .u = 4, .v = 18, .r = 128U, .g = 128U, .b = 128U},
    }};
    EmitAndRefPolyFt4(ref, q, tpage, 0U, false, false);
}

void RowSpritesAndRects(RefGpu& ref)
{
    ref.tex = BuildUniqueTex15();
    UploadTexPage16(ref.tex);
    SyncDrawMode(ref, 2, 0, false, false, false);

    EmitAndRefTile(ref, 2, 2, 10, 8, 200U, 80U, 40U);

    auto* t1 = AllocPrim<TILE_1>();
    SetTile1(t1);
    t1->r0 = 40U;
    t1->g0 = 200U;
    t1->b0 = 240U;
    t1->x0 = 15;
    t1->y0 = 4;
    SubmitPrim(t1);
    ref.DrawRect(15, 4, 1, 1, 0, 0, 40U, 200U, 240U, false, true, false);

    EmitAndRefSprt(ref, 2, 16, 12, 10, 4, 6, 0U, false, false);
    EmitAndRefSprt(ref, 16, 16, 1, 1, 9, 11, 0U, false, false);

    SyncDrawMode(ref, 2, 0, false, true, true);
    EmitAndRefSprt(ref, 24, 16, 12, 10, 15, 15, 0U, false, false);
}

void RowLines(RefGpu& ref)
{
    SyncDrawMode(ref, 2, 0, false, false, false);
    EmitAndRefLine(ref, 4, 4, 19, 4, 240U, 32U, 32U);
    EmitAndRefLine(ref, 19, 8, 4, 8, 32U, 240U, 32U);
    EmitAndRefLine(ref, 24, 4, 24, 19, 32U, 32U, 240U);
    EmitAndRefLine(ref, 28, 19, 28, 4, 240U, 240U, 32U);
    EmitAndRefLine(ref, 34, 10, 34, 10, 240U, 32U, 240U);
}

void RowLinesDiagonal(RefGpu& ref)
{
    SyncDrawMode(ref, 2, 0, false, false, false);
    EmitAndRefLine(ref, 4, 4, 14, 5, 240U, 120U, 32U);
    EmitAndRefLine(ref, 4, 12, 11, 19, 32U, 200U, 240U);
    EmitAndRefLine(ref, 14, 28, 4, 25, 240U, 64U, 200U);
    EmitAndRefLine(ref, 30, 4, 26, 18, 64U, 240U, 96U);
    EmitAndRefLine(ref, 40, 20, 45, 5, 240U, 224U, 64U);
}

void UploadSemiBandTexture(RefGpu& ref)
{
    for (int y = 0; y < 12; ++y)
    {
        for (int x = 0; x < 16; ++x)
        {
            std::uint16_t px = 0U;
            if (x >= 4 && x < 8)
            {
                px = Rgb5551(28U, 4U, 4U, false);
            }
            else if (x >= 8 && x < 12)
            {
                px = Rgb5551(24U, 12U, 8U, true);
            }
            else if (x >= 12)
            {
                px = kStpBit;
            }
            ref.tex[GridIdx(x, y, kTexPageSize)] = px;
        }
    }
    UploadTexPage16(ref.tex);
}

void RowSemiTransparency(RefGpu& ref)
{
    EmitAndRefTile(ref, 0, 0, kRuleCanvas, 40, 128U, 128U, 128U);
    for (int abr = 0; abr < 4; ++abr)
    {
        SyncDrawMode(ref, 2, abr, false, false, false);
        const int x0 = 2 + (abr * 16);
        auto* q = AllocPrim<POLY_F4>();
        SetPolyF4(q);
        SetSemiTrans(q, 1);
        q->r0 = 128U;
        q->g0 = 64U;
        q->b0 = 32U;
        q->x0 = static_cast<std::int16_t>(x0);
        q->y0 = 4;
        q->x1 = static_cast<std::int16_t>(x0 + 10);
        q->y1 = 4;
        q->x2 = static_cast<std::int16_t>(x0);
        q->y2 = 16;
        q->x3 = static_cast<std::int16_t>(x0 + 10);
        q->y3 = 16;
        SubmitPrim(q);
        const RefVertex v0{.x = x0, .y = 4, .r = 128U, .g = 64U, .b = 32U};
        const RefVertex v1{.x = x0 + 10, .y = 4, .r = 128U, .g = 64U, .b = 32U};
        const RefVertex v2{.x = x0, .y = 16, .r = 128U, .g = 64U, .b = 32U};
        const RefVertex v3{.x = x0 + 10, .y = 16, .r = 128U, .g = 64U, .b = 32U};
        ref.DrawTri(v0, v1, v2, false, true, true, false);
        ref.DrawTri(v1, v3, v2, false, true, true, false);
    }

    UploadSemiBandTexture(ref);
    SyncDrawMode(ref, 2, 0, false, false, false);
    EmitAndRefSprt(ref, 4, 22, 16, 10, 0, 0, 0U, false, true);
}

void RowFadeSemi5Bit(RefGpu& ref)
{
    // Verify PS1 fade-pass blend maths: 8-bit -> 5-bit truncation (>> 3) before blending, clamping
    // at [0, 31], undithered TILE fade passes, and dithered semi-transparent POLY_G4 across abr
    // 0..3.
    SyncDrawMode(ref, 2, 0, false, false, false);
    EmitAndRefTile(ref, 0, 0, kRuleCanvas, 48, 173U, 99U, 29U);
    for (int abr = 0; abr < 4; ++abr)
    {
        SyncDrawMode(ref, 2, abr, true, false, false);
        const int x0 = 2 + (abr * 15);
        // Semi-transparent TILE with non-multiple-of-8 fade colour must NOT dither and must
        // truncate each 8-bit channel via >> 3 before 5-bit semi-transparency blending.
        EmitAndRefTile(ref, x0, 4, 12, 16, 117U, 103U, 45U, true);

        // Semi-transparent Gouraud quad with dither=true applies dither before >> 3 and blending.
        auto* q = AllocPrim<POLY_G4>();
        SetPolyG4(q);
        SetSemiTrans(q, 1);
        q->r0 = q->r1 = q->r2 = q->r3 = 117U;
        q->g0 = q->g1 = q->g2 = q->g3 = 103U;
        q->b0 = q->b1 = q->b2 = q->b3 = 45U;
        q->x0 = static_cast<std::int16_t>(x0);
        q->y0 = 24;
        q->x1 = static_cast<std::int16_t>(x0 + 12);
        q->y1 = 24;
        q->x2 = static_cast<std::int16_t>(x0);
        q->y2 = 40;
        q->x3 = static_cast<std::int16_t>(x0 + 12);
        q->y3 = 40;
        SubmitPrim(q);
        const RefVertex v0{.x = x0, .y = 24, .r = 117U, .g = 103U, .b = 45U};
        const RefVertex v1{.x = x0 + 12, .y = 24, .r = 117U, .g = 103U, .b = 45U};
        const RefVertex v2{.x = x0, .y = 40, .r = 117U, .g = 103U, .b = 45U};
        const RefVertex v3{.x = x0 + 12, .y = 40, .r = 117U, .g = 103U, .b = 45U};
        ref.DrawTri(v0, v1, v2, false, true, true, true);
        ref.DrawTri(v1, v3, v2, false, true, true, true);
    }
}

void RowTextureWindow(RefGpu& ref)
{
    ref.tex = BuildUniqueTex15();
    UploadTexPage16(ref.tex);
    SyncDrawMode(ref, 2, 0, false, false, false);

    RECT tw{16, 24, 8, 16};
    auto* twin = AllocPrim<DR_TWIN>();
    SetTexWindow(twin, &tw);
    SubmitPrim(twin);
    ref.tw_mask_x = 7;
    ref.tw_mask_y = 15;
    ref.tw_off_x = 16 & ~7;
    ref.tw_off_y = 24 & ~15;

    const std::uint16_t tpage = GetTPage(2, 0, kTexPageX, kTexPageY);
    const std::array<RefVertex, 4> q = {{
        {.x = 4, .y = 4, .u = 0, .v = 0, .r = 128U, .g = 128U, .b = 128U},
        {.x = 36, .y = 4, .u = 32, .v = 0, .r = 128U, .g = 128U, .b = 128U},
        {.x = 4, .y = 36, .u = 0, .v = 32, .r = 128U, .g = 128U, .b = 128U},
        {.x = 36, .y = 36, .u = 32, .v = 32, .r = 128U, .g = 128U, .b = 128U},
    }};
    EmitAndRefPolyFt4(ref, q, tpage, 0U, false, false);
    EmitAndRefSprt(ref, 40, 4, 20, 20, 0, 0, 0U, false, false);
}

void RowMaskBit(RefGpu& ref)
{
    SyncDrawMode(ref, 2, 0, false, false, false);
    SyncMaskBits(ref, true, false);
    EmitAndRefTile(ref, 4, 4, 16, 16, 248U, 0U, 0U);
    SyncMaskBits(ref, false, true);
    EmitAndRefTile(ref, 12, 4, 16, 16, 0U, 248U, 0U);
    SyncMaskBits(ref, false, false);
    EmitAndRefTile(ref, 8, 12, 16, 12, 0U, 0U, 248U);
}

void EmitFlatGouraudQuad(RefGpu& ref, int x0, int y0, std::uint8_t r, std::uint8_t g,
                         std::uint8_t b)
{
    auto* p = AllocPrim<POLY_G4>();
    SetPolyG4(p);
    p->r0 = p->r1 = p->r2 = p->r3 = r;
    p->g0 = p->g1 = p->g2 = p->g3 = g;
    p->b0 = p->b1 = p->b2 = p->b3 = b;
    p->x0 = static_cast<std::int16_t>(x0);
    p->y0 = static_cast<std::int16_t>(y0);
    p->x1 = static_cast<std::int16_t>(x0 + 12);
    p->y1 = static_cast<std::int16_t>(y0);
    p->x2 = static_cast<std::int16_t>(x0);
    p->y2 = static_cast<std::int16_t>(y0 + 12);
    p->x3 = static_cast<std::int16_t>(x0 + 12);
    p->y3 = static_cast<std::int16_t>(y0 + 12);
    SubmitPrim(p);
    const RefVertex v0{.x = x0, .y = y0, .r = r, .g = g, .b = b};
    const RefVertex v1{.x = x0 + 12, .y = y0, .r = r, .g = g, .b = b};
    const RefVertex v2{.x = x0, .y = y0 + 12, .r = r, .g = g, .b = b};
    const RefVertex v3{.x = x0 + 12, .y = y0 + 12, .r = r, .g = g, .b = b};
    ref.DrawTri(v0, v1, v2, false, true, false, true);
    ref.DrawTri(v1, v3, v2, false, true, false, true);
}

void RowDithering(RefGpu& ref)
{
    std::ranges::fill(ref.tex, Rgb5551(31U, 31U, 31U, false));
    UploadTexPage16(ref.tex);
    const std::uint16_t tpage = GetTPage(2, 0, kTexPageX, kTexPageY);
    constexpr std::uint8_t kR = 15U;
    constexpr std::uint8_t kG = 19U;
    constexpr std::uint8_t kB = 23U;

    SyncDrawMode(ref, 2, 0, true, false, false);
    EmitFlatGouraudQuad(ref, 4, 4, kR, kG, kB);

    const std::array<RefVertex, 4> mod_q = {{
        {.x = 20, .y = 4, .u = 0, .v = 0, .r = kR, .g = kG, .b = kB},
        {.x = 32, .y = 4, .u = 12, .v = 0, .r = kR, .g = kG, .b = kB},
        {.x = 20, .y = 16, .u = 0, .v = 12, .r = kR, .g = kG, .b = kB},
        {.x = 32, .y = 16, .u = 12, .v = 12, .r = kR, .g = kG, .b = kB},
    }};
    EmitAndRefPolyFt4(ref, mod_q, tpage, 0U, true, false);
    EmitAndRefTile(ref, 36, 4, 12, 12, kR, kG, kB);

    SyncDrawMode(ref, 2, 0, false, false, false);
    EmitFlatGouraudQuad(ref, 4, 24, kR, kG, kB);
}

void RowOffsetAndClip(RefGpu& ref)
{
    SyncDrawMode(ref, 2, 0, false, false, false);
    SyncClip(ref, 12, 12, 35, 31);
    SyncOffset(ref, 10, -600);
    EmitAndRefTile(ref, -4, 608, 24, 20, 48U, 200U, 96U);

    ref.clip_x0 = 20;
    ref.clip_y0 = 16;
    SubmitRawGp0(0xE3000000U | (16U << 10U) | 20U);
    EmitAndRefTile(ref, 4, 610, 32, 24, 224U, 160U, 32U);

    SyncClip(ref, 30, 30, 20, 20);
    SyncOffset(ref, 0, 0);
    EmitAndRefTile(ref, 0, 0, kRuleCanvas, kRuleCanvas, 248U, 0U, 0U);
}

void DrawClut4Sample(RefGpu& ref)
{
    std::array<std::uint16_t, 16> clut4{};
    for (int i = 1; i < 16; ++i)
    {
        clut4[static_cast<std::size_t>(i)] =
            Rgb5551(static_cast<unsigned>(i * 2), static_cast<unsigned>(31 - i), 8U, (i & 1) != 0);
    }
    RECT c4_rect{0, kClut4Y, 16, 1};
    LoadImage(&c4_rect, reinterpret_cast<std::uint32_t*>(clut4.data()));
    DrawSync(0);

    std::ranges::fill(ref.tex, 0U);
    for (int y = 0; y < 16; ++y)
    {
        for (int x = 0; x < 16; x += 4)
        {
            std::uint16_t packed = 0U;
            for (int k = 0; k < 4; ++k)
            {
                const auto idx = static_cast<std::uint16_t>(((x + k) + y) & 0xF);
                packed = static_cast<std::uint16_t>(packed | (idx << (k * 4)));
            }
            ref.tex[GridIdx(x >> 2, y, kTexPageSize)] = packed;
        }
    }
    std::ranges::copy(clut4, ref.clut.begin());
    UploadTexPage16(ref.tex);
    SyncDrawMode(ref, 0, 0, false, false, false);
    EmitAndRefSprt(ref, 4, 4, 16, 16, 0, 0, GetClut(0, kClut4Y), false, false);
}

void DrawClut8Sample(RefGpu& ref)
{
    std::array<std::uint16_t, 256> clut8{};
    for (int i = 1; i < 256; ++i)
    {
        clut8[static_cast<std::size_t>(i)] =
            Rgb5551(static_cast<unsigned>(i) & 31U, static_cast<unsigned>(i >> 3) & 31U,
                    static_cast<unsigned>(31 - (i & 31)), false);
    }
    RECT c8_rect{0, kClut8Y, 256, 1};
    LoadImage(&c8_rect, reinterpret_cast<std::uint32_t*>(clut8.data()));
    DrawSync(0);
    for (int y = 0; y < 16; ++y)
    {
        for (int x = 0; x < 16; x += 2)
        {
            const auto lo = static_cast<std::uint16_t>(((x * 13) + (y * 7)) & 0xFF);
            const auto hi = static_cast<std::uint16_t>((((x + 1) * 13) + (y * 7)) & 0xFF);
            ref.tex[GridIdx(x >> 1, y, kTexPageSize)] = static_cast<std::uint16_t>(lo | (hi << 8U));
        }
    }
    ref.clut = clut8;
    UploadTexPage16(ref.tex);
    SyncDrawMode(ref, 1, 0, false, false, false);
    EmitAndRefSprt(ref, 24, 4, 16, 16, 0, 0, GetClut(0, kClut8Y), false, false);
}

void RowClutFormats(RefGpu& ref)
{
    DrawClut4Sample(ref);
    DrawClut8Sample(ref);
    ref.tex = BuildUniqueTex15();
    UploadTexPage16(ref.tex);
    SyncDrawMode(ref, 2, 0, false, false, false);
    EmitAndRefSprt(ref, 44, 4, 16, 16, 0, 0, 0U, false, false);
}

void RowSpriteBoundsClip(RefGpu& ref)
{
    ref.tex = BuildUniqueTex15();
    UploadTexPage16(ref.tex);
    SyncDrawMode(ref, 2, 0, false, false, false);

    SyncClip(ref, 16, 16, 35, 35);
    SyncOffset(ref, 16, 16);
    EmitAndRefSprt(ref, -6, -6, 14, 14, 0, 0, 0U, false, false);
    EmitAndRefSprt(ref, 14, 14, 14, 14, 16, 16, 0U, false, false);

    const std::uint16_t tpage = GetTPage(2, 0, kTexPageX, kTexPageY);
    const std::array<RefVertex, 4> char_q = {{
        {.x = -4, .y = 6, .u = 28, .v = 0, .r = 128U, .g = 128U, .b = 128U},
        {.x = 24, .y = 6, .u = 0, .v = 0, .r = 128U, .g = 128U, .b = 128U},
        {.x = -4, .y = 14, .u = 28, .v = 8, .r = 128U, .g = 128U, .b = 128U},
        {.x = 24, .y = 14, .u = 0, .v = 8, .r = 128U, .g = 128U, .b = 128U},
    }};
    EmitAndRefPolyFt4(ref, char_q, tpage, 0U, false, false);

    SyncClip(ref, 0, 0, 11, 11);
    SyncOffset(ref, 0, 0);
    EmitAndRefSprt(ref, -4, -4, 12, 12, 2, 2, 0U, false, false);
}

struct DiffSummary
{
    int count = 0;
    int first_x = -1;
    int first_y = -1;
    std::uint16_t expected = 0;
    std::uint16_t actual = 0;
};

DiffSummary CompareVram1x(const RefGpu& ref)
{
    const auto actual = ReadVram(0, 0, kRuleCanvas, kRuleCanvas);
    DiffSummary diff{};
    for (int y = 0; y < kRuleCanvas; ++y)
    {
        for (int x = 0; x < kRuleCanvas; ++x)
        {
            const std::size_t idx = GridIdx(x, y, kRuleCanvas);
            if (actual[idx] != ref.fb[idx])
            {
                if (diff.count == 0)
                {
                    diff.first_x = x;
                    diff.first_y = y;
                    diff.expected = ref.fb[idx];
                    diff.actual = actual[idx];
                }
                ++diff.count;
            }
        }
    }
    return diff;
}

DiffSummary CompareCapturedNx(const RefGpu& ref)
{
    DiffSummary diff{};
    int cw = 0;
    int ch = 0;
    unsigned char* rgb = frontend::AllocCapturedFrame(cw, ch);
    CHECK(rgb != nullptr);
    if (rgb == nullptr)
    {
        diff.count = -1;
        return diff;
    }
    const int dim = kRuleCanvas * ref.scale;
    for (int y = 0; y < dim; ++y)
    {
        for (int x = 0; x < dim; ++x)
        {
            const std::size_t off = GridIdx(x, y, cw) * 3U;
            const std::uint16_t got = PackRgb555(rgb[off], rgb[off + 1U], rgb[off + 2U]);
            const auto want = static_cast<std::uint16_t>(ref.fb[GridIdx(x, y, dim)] & ~kStpBit);
            if (got != want)
            {
                if (diff.count == 0)
                {
                    diff.first_x = x;
                    diff.first_y = y;
                    diff.expected = want;
                    diff.actual = got;
                }
                ++diff.count;
            }
        }
    }
    std::free(rgb);
    return diff;
}

struct ConformanceRow
{
    const char* name = nullptr;
    void (*run)(RefGpu&) = nullptr;
};

void RunConformanceRow(const ConformanceRow& row)
{
    BeginCanvas(1U);
    RefGpu ref1(1);
    row.run(ref1);
    const DiffSummary d1_vram = CompareVram1x(ref1);
    const DiffSummary d1_cap = CompareCapturedNx(ref1);

    BeginCanvas(4U);
    RefGpu ref4(4);
    row.run(ref4);
    const DiffSummary d4 = CompareCapturedNx(ref4);

    if (d1_vram.count != 0 || d1_cap.count != 0 || d4.count != 0)
    {
        std::fprintf(
            stderr,
            "conformance [%s]: FAIL 1x_vram=%d (%d,%d want=0x%04x got=0x%04x) "
            "1x_cap=%d (%d,%d want=0x%04x got=0x%04x) 4x=%d (%d,%d want=0x%04x got=0x%04x)\n",
            row.name, d1_vram.count, d1_vram.first_x, d1_vram.first_y, d1_vram.expected,
            d1_vram.actual, d1_cap.count, d1_cap.first_x, d1_cap.first_y, d1_cap.expected,
            d1_cap.actual, d4.count, d4.first_x, d4.first_y, d4.expected, d4.actual);
        ++s_failures;
    }
}

void TestPs1RuleConformanceTable()
{
    static constexpr std::array<ConformanceRow, 12> kRows = {{
        {"poly_flat_and_tex", &RowPolyFlatAndTex},
        {"sprites_and_rects", &RowSpritesAndRects},
        {"lines", &RowLines},
        {"lines_diagonal", &RowLinesDiagonal},
        {"semi_transparency", &RowSemiTransparency},
        {"fade_semi_5bit", &RowFadeSemi5Bit},
        {"texture_window", &RowTextureWindow},
        {"mask_bit", &RowMaskBit},
        {"dithering", &RowDithering},
        {"offset_and_clip", &RowOffsetAndClip},
        {"clut_formats", &RowClutFormats},
        {"sprite_bounds_clip", &RowSpriteBoundsClip},
    }};
    for (const ConformanceRow& row : kRows)
    {
        RunConformanceRow(row);
    }
}

void TestLazyDstNxAllocation()
{
    constexpr std::uint64_t kOneMiB = 1024ULL * 1024ULL;
    BeginCanvas(1U);
    const std::uint64_t bytes_1x = frontend::GetVideoStats().vram_used_bytes;
    CHECK(bytes_1x < 16ULL * kOneMiB);

    BeginCanvas(8U);
    auto* opaque = AllocPrim<POLY_F4>();
    setPolyF4(opaque);
    setRGB0(opaque, 0x80, 0x40, 0x20);
    setXY4(opaque, 0, 0, 32, 0, 0, 32, 32, 32);
    SubmitPrim(opaque);
    const std::uint64_t bytes_8x_opaque = frontend::GetVideoStats().vram_used_bytes;
    CHECK(bytes_8x_opaque < 160ULL * kOneMiB);

    auto* semi = AllocPrim<POLY_F4>();
    setPolyF4(semi);
    setSemiTrans(semi, 1);
    setRGB0(semi, 0x40, 0x40, 0x40);
    setXY4(semi, 8, 8, 24, 8, 8, 24, 24, 24);
    SubmitPrim(semi);
    const std::uint64_t bytes_8x_semi = frontend::GetVideoStats().vram_used_bytes;
    CHECK(bytes_8x_semi >= bytes_8x_opaque + (120ULL * kOneMiB));

    BeginCanvas(1U);
    const std::uint64_t bytes_back_1x = frontend::GetVideoStats().vram_used_bytes;
    CHECK(bytes_back_1x == bytes_1x);
}

void TestLoadImageContentHashDedup()
{
    BeginCanvas(1U);
    constexpr int kUploadX = 512;
    constexpr int kUploadY = 64;
    constexpr int kUploadW = 16;
    constexpr int kUploadH = 16;
    constexpr std::uint16_t kPatA = Rgb5551(31U, 8U, 4U, false);
    constexpr std::uint16_t kPatB = Rgb5551(4U, 31U, 12U, true);

    std::vector<std::uint16_t> pixels(static_cast<std::size_t>(kUploadW) * kUploadH, kPatA);
    pixels[0] = kPatB;
    RECT upload_rect{static_cast<std::int16_t>(kUploadX), static_cast<std::int16_t>(kUploadY),
                     static_cast<std::int16_t>(kUploadW), static_cast<std::int16_t>(kUploadH)};

    const frontend::VideoStats s0 = frontend::GetVideoStats();
    LoadImage(&upload_rect, reinterpret_cast<std::uint32_t*>(pixels.data()));
    DrawSync(0);
    const frontend::VideoStats s1 = frontend::GetVideoStats();
    CHECK(s1.vram_upload_total == s0.vram_upload_total + 1U);
    CHECK(s1.vram_upload_skips == s0.vram_upload_skips);

    // Repeat identical LoadImage at same rect -> skipped by content hash.
    LoadImage(&upload_rect, reinterpret_cast<std::uint32_t*>(pixels.data()));
    DrawSync(0);
    const frontend::VideoStats s2 = frontend::GetVideoStats();
    CHECK(s2.vram_upload_total == s1.vram_upload_total + 1U);
    CHECK(s2.vram_upload_skips == s1.vram_upload_skips + 1U);
    CHECK(ReadVram(kUploadX, kUploadY, kUploadW, kUploadH) == pixels);

    // Overwrite overlapping VRAM via ClearImage -> subsequent identical LoadImage MUST NOT skip.
    RECT clobber{static_cast<std::int16_t>(kUploadX), static_cast<std::int16_t>(kUploadY), 4, 4};
    ClearImage(&clobber, 0, 0, 0);
    DrawSync(0);
    LoadImage(&upload_rect, reinterpret_cast<std::uint32_t*>(pixels.data()));
    DrawSync(0);
    const frontend::VideoStats s3 = frontend::GetVideoStats();
    CHECK(s3.vram_upload_total == s2.vram_upload_total + 1U);
    CHECK(s3.vram_upload_skips == s2.vram_upload_skips);
    CHECK(ReadVram(kUploadX, kUploadY, kUploadW, kUploadH) == pixels);

    // Flip 1 pixel -> content hash changes -> NOT skipped and updates VRAM.
    pixels[17] = kPatB;
    LoadImage(&upload_rect, reinterpret_cast<std::uint32_t*>(pixels.data()));
    DrawSync(0);
    const frontend::VideoStats s4 = frontend::GetVideoStats();
    CHECK(s4.vram_upload_total == s3.vram_upload_total + 1U);
    CHECK(s4.vram_upload_skips == s3.vram_upload_skips);
    CHECK(ReadVram(kUploadX, kUploadY, kUploadW, kUploadH) == pixels);
}

struct PresentBorderCase
{
    int win_w;
    int win_h;
    frontend::AspectMode mode;
    int dst_x;
    int dst_y;
    int dst_w;
    int dst_h;
    bool cropped;
};

bool PixelMatches(const unsigned char* rgb, int stride_w, int x, int y, unsigned char r,
                  unsigned char g, unsigned char b)
{
    const std::size_t off = GridIdx(x, y, stride_w) * 3U;
    constexpr int kTol = 20;
    return std::abs(static_cast<int>(rgb[off]) - static_cast<int>(r)) <= kTol &&
           std::abs(static_cast<int>(rgb[off + 1U]) - static_cast<int>(g)) <= kTol &&
           std::abs(static_cast<int>(rgb[off + 2U]) - static_cast<int>(b)) <= kTol;
}

void UploadBorderTestFrame()
{
    constexpr int kW = 320;
    constexpr int kH = 240;
    std::vector<std::uint16_t> frame(static_cast<std::size_t>(kW) * static_cast<std::size_t>(kH),
                                     Rgb5551(8U, 8U, 8U));
    for (int x = 0; x < kW; ++x)
    {
        frame[GridIdx(x, 0, kW)] = Rgb5551(31U, 0U, 0U);
        frame[GridIdx(x, kH - 1, kW)] = Rgb5551(0U, 31U, 0U);
        frame[GridIdx(x, 30, kW)] = Rgb5551(0U, 31U, 31U);
        frame[GridIdx(x, 209, kW)] = Rgb5551(31U, 0U, 31U);
    }
    for (int y = 1; y < kH - 1; ++y)
    {
        frame[GridIdx(0, y, kW)] = Rgb5551(0U, 0U, 31U);
        frame[GridIdx(kW - 1, y, kW)] = Rgb5551(31U, 31U, 0U);
    }
    RECT rect{0, 0, kW, kH};
    LoadImage(&rect, reinterpret_cast<std::uint32_t*>(frame.data()));
    DrawSync(0);
    DISPENV disp{};
    SetDefDispEnv(&disp, 0, 0, kW, kH);
    PutDispEnv(&disp);
    SetDispMask(1);
}

void CheckPresentBorderCase(const PresentBorderCase& c)
{
    frontend::SetAspectMode(static_cast<int>(c.mode));
    unsigned char* rgb = frontend::AllocCapturedPresentFrame(c.win_w, c.win_h);
    CHECK(rgb != nullptr);
    if (rgb == nullptr)
    {
        return;
    }
    const int mid_x = c.win_w / 2;
    const int mid_y = c.win_h / 2;
    CHECK(PixelMatches(rgb, c.win_w, c.dst_x, mid_y, 0U, 0U, 248U));
    CHECK(PixelMatches(rgb, c.win_w, c.dst_x + c.dst_w - 1, mid_y, 248U, 248U, 0U));
    const unsigned char top_r = c.cropped ? 0U : 248U;
    const unsigned char top_g = c.cropped ? 248U : 0U;
    const unsigned char top_b = c.cropped ? 248U : 0U;
    const unsigned char bot_r = c.cropped ? 248U : 0U;
    const unsigned char bot_g = c.cropped ? 0U : 248U;
    const unsigned char bot_b = c.cropped ? 248U : 0U;
    CHECK(PixelMatches(rgb, c.win_w, mid_x, c.dst_y, top_r, top_g, top_b));
    CHECK(PixelMatches(rgb, c.win_w, mid_x, c.dst_y + c.dst_h - 1, bot_r, bot_g, bot_b));
    if (c.dst_x > 0)
    {
        CHECK(PixelMatches(rgb, c.win_w, c.dst_x - 1, mid_y, 0U, 0U, 0U));
        CHECK(PixelMatches(rgb, c.win_w, c.dst_x + c.dst_w, mid_y, 0U, 0U, 0U));
    }
    if (c.dst_y > 0)
    {
        CHECK(PixelMatches(rgb, c.win_w, mid_x, c.dst_y - 1, 0U, 0U, 0U));
        CHECK(PixelMatches(rgb, c.win_w, mid_x, c.dst_y + c.dst_h, 0U, 0U, 0U));
    }
    std::free(rgb);
}

void TestPresentAspectModes()
{
    frontend::SetInternalResolution(1U);
    frontend::SetPresentShader(1);
    UploadBorderTestFrame();
    constexpr std::array<PresentBorderCase, 8> kCases = {{
        {640, 360, frontend::AspectMode::FourThree, 80, 0, 480, 360, false},
        {640, 360, frontend::AspectMode::Integer, 160, 60, 320, 240, false},
        {640, 360, frontend::AspectMode::Stretch, 0, 0, 640, 360, false},
        {640, 360, frontend::AspectMode::Crop16x9, 0, 0, 640, 360, true},
        {1280, 720, frontend::AspectMode::FourThree, 160, 0, 960, 720, false},
        {1280, 720, frontend::AspectMode::Integer, 160, 0, 960, 720, false},
        {1280, 720, frontend::AspectMode::Stretch, 0, 0, 1280, 720, false},
        {1280, 720, frontend::AspectMode::Crop16x9, 0, 0, 1280, 720, true},
    }};
    for (const PresentBorderCase& c : kCases)
    {
        CheckPresentBorderCase(c);
    }
    frontend::SetAspectMode(0);
    frontend::SetPresentShader(0);
}

std::vector<unsigned char> CaptureFrameVec(int& w, int& h)
{
    unsigned char* raw = frontend::AllocCapturedFrame(w, h);
    CHECK(raw != nullptr);
    if (raw == nullptr)
    {
        return {};
    }
    const std::size_t bytes = static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 3U;
    std::vector<unsigned char> out(raw, raw + bytes);
    std::free(raw);
    return out;
}

std::vector<unsigned char> CapturePresentVec(int w, int h)
{
    unsigned char* raw = frontend::AllocCapturedPresentFrame(w, h);
    CHECK(raw != nullptr);
    if (raw == nullptr)
    {
        return {};
    }
    const std::size_t bytes = static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 3U;
    std::vector<unsigned char> out(raw, raw + bytes);
    std::free(raw);
    return out;
}

struct GreenBandStats
{
    int mid_greens = 0;
    int red_leaks = 0;
};

GreenBandStats AnalyzeGreenBand(const std::vector<unsigned char>& rgb, int stride, int x0, int y0,
                                int w, int h)
{
    GreenBandStats stats{};
    for (int y = y0; y < y0 + h; ++y)
    {
        for (int x = x0; x < x0 + w; ++x)
        {
            const std::size_t off = GridIdx(x, y, stride) * 3U;
            const unsigned r = rgb[off];
            const unsigned g = rgb[off + 1U];
            const unsigned b = rgb[off + 2U];
            if (IsRedRgb8(r, g, b))
            {
                ++stats.red_leaks;
            }
            if (g > 48U && g < 210U && r < 24U && b < 24U)
            {
                ++stats.mid_greens;
            }
        }
    }
    return stats;
}

std::vector<std::uint16_t> BuildFilterTestTexture()
{
    std::vector<std::uint16_t> tex(static_cast<std::size_t>(kTexPageSize) *
                                       static_cast<std::size_t>(kTexPageSize),
                                   Rgb5551(31U, 0U, 0U));
    const auto fill_stripes = [&](int x0, int y0, int w, int h)
    {
        for (int y = y0; y < y0 + h; ++y)
        {
            for (int x = x0; x < x0 + w; ++x)
            {
                tex[GridIdx(x, y, kTexPageSize)] =
                    ((x & 1) == 0) ? Rgb5551(0U, 31U, 0U) : Rgb5551(0U, 4U, 0U);
            }
        }
    };
    fill_stripes(32, 32, 8, 8);
    fill_stripes(248, 0, 8, 8);
    return tex;
}

std::vector<unsigned char> RenderTexFilterScene(const std::vector<std::uint16_t>& tex,
                                                frontend::TextureFilter mode, int& cw, int& ch)
{
    const std::uint16_t tpage = GetTPage(2, 0, kTexPageX, kTexPageY);
    BeginCanvas(4U);
    UploadTexPage16(tex);
    frontend::SetTextureFilter(static_cast<int>(mode));

    EmitFt4(8, 8, 24, 8, 8, 24, 24, 24, 32U, 32U, 39U, 39U, tpage);

    auto* dm = AllocPrim<DR_MODE>();
    SetDrawMode(dm, 0, 0, tpage, nullptr);
    SubmitPrim(dm);

    const auto draw_sprt = [](std::int16_t x0, std::uint8_t u0, std::uint8_t v0)
    {
        auto* sp = AllocPrim<SPRT>();
        SetSprt(sp);
        SetShadeTex(sp, 1);
        sp->x0 = x0;
        sp->y0 = 8;
        sp->w = 8;
        sp->h = 8;
        sp->u0 = u0;
        sp->v0 = v0;
        SubmitPrim(sp);
    };
    draw_sprt(40, 32U, 32U);
    draw_sprt(64, 248U, 0U);
    return CaptureFrameVec(cw, ch);
}

void CheckTexFilterBand(const std::vector<unsigned char>& rgb, int cw, bool expect_blended)
{
    const auto poly = AnalyzeGreenBand(rgb, cw, 8 * 4, 8 * 4, 16 * 4, 16 * 4);
    const auto sprt = AnalyzeGreenBand(rgb, cw, 40 * 4, 8 * 4, 8 * 4, 8 * 4);
    const auto edge = AnalyzeGreenBand(rgb, cw, 64 * 4, 8 * 4, 8 * 4, 8 * 4);
    CHECK(poly.red_leaks == 0 && sprt.red_leaks == 0 && edge.red_leaks == 0);
    if (expect_blended)
    {
        CHECK(poly.mid_greens > 0 && sprt.mid_greens > 0 && edge.mid_greens > 0);
    }
    else
    {
        CHECK(poly.mid_greens == 0 && sprt.mid_greens == 0 && edge.mid_greens == 0);
    }
}

void TestTextureFilterSelectors()
{
    const auto tex = BuildFilterTestTexture();
    int cw = 0;
    int ch = 0;
    const auto nearest = RenderTexFilterScene(tex, frontend::TextureFilter::Nearest, cw, ch);
    const auto bilinear = RenderTexFilterScene(tex, frontend::TextureFilter::Bilinear, cw, ch);
    const auto sharp = RenderTexFilterScene(tex, frontend::TextureFilter::SharpBilinear, cw, ch);
    const auto pixel_aa = RenderTexFilterScene(tex, frontend::TextureFilter::PixelArtAA, cw, ch);
    frontend::SetTextureFilter(static_cast<int>(frontend::TextureFilter::Nearest));

    CheckTexFilterBand(nearest, cw, false);
    CheckTexFilterBand(bilinear, cw, true);
    CheckTexFilterBand(sharp, cw, true);
    CHECK(sharp != nearest && sharp != bilinear);
    const auto aa_poly = AnalyzeGreenBand(pixel_aa, cw, 8 * 4, 8 * 4, 16 * 4, 16 * 4);
    const auto aa_sprt = AnalyzeGreenBand(pixel_aa, cw, 40 * 4, 8 * 4, 8 * 4, 8 * 4);
    const auto aa_edge = AnalyzeGreenBand(pixel_aa, cw, 64 * 4, 8 * 4, 8 * 4, 8 * 4);
    CHECK(aa_poly.red_leaks == 0 && aa_sprt.red_leaks == 0 && aa_edge.red_leaks == 0);
    CHECK(aa_poly.mid_greens > 0 && aa_sprt.mid_greens == 0 && aa_edge.mid_greens == 0);
}

void UploadStripePatternFrame()
{
    constexpr int kW = 320;
    constexpr int kH = 240;
    std::vector<std::uint16_t> frame(static_cast<std::size_t>(kW) * static_cast<std::size_t>(kH),
                                     Rgb5551(2U, 2U, 2U));
    for (int y = 0; y < kH; ++y)
    {
        for (int x = 0; x < kW; ++x)
        {
            if ((x & 1) == 0)
            {
                frame[GridIdx(x, y, kW)] = Rgb5551(30U, 30U, 30U);
            }
        }
    }
    RECT rect{0, 0, kW, kH};
    LoadImage(&rect, reinterpret_cast<std::uint32_t*>(frame.data()));
    DrawSync(0);
    DISPENV disp{};
    SetDefDispEnv(&disp, 0, 0, kW, kH);
    PutDispEnv(&disp);
    SetDispMask(1);
}

void TestOutputFilterSelectors()
{
    BeginCanvas(1U);
    frontend::SetPostFilter(static_cast<int>(frontend::PostFilter::None));
    frontend::SetAspectMode(static_cast<int>(frontend::AspectMode::Stretch));
    UploadStripePatternFrame();

    int gw = 0;
    int gh = 0;
    const auto base_game = CaptureFrameVec(gw, gh);
    constexpr int kOutW = 800;
    constexpr int kOutH = 600;

    frontend::SetOutputFilter(static_cast<int>(frontend::OutputFilter::Nearest));
    const auto out_nearest = CapturePresentVec(kOutW, kOutH);
    const auto game_nearest = CaptureFrameVec(gw, gh);

    frontend::SetOutputFilter(static_cast<int>(frontend::OutputFilter::Bilinear));
    const auto out_bilinear = CapturePresentVec(kOutW, kOutH);
    const auto game_bilinear = CaptureFrameVec(gw, gh);

    frontend::SetOutputFilter(static_cast<int>(frontend::OutputFilter::SharpBilinear));
    const auto out_sharp = CapturePresentVec(kOutW, kOutH);
    const auto game_sharp = CaptureFrameVec(gw, gh);

    frontend::SetOutputFilter(static_cast<int>(frontend::OutputFilter::Bicubic));
    const auto out_bicubic = CapturePresentVec(kOutW, kOutH);
    const auto game_bicubic = CaptureFrameVec(gw, gh);

    frontend::SetOutputFilter(static_cast<int>(frontend::OutputFilter::SharpBilinear));
    frontend::SetAspectMode(static_cast<int>(frontend::AspectMode::FourThree));

    // Each output filter pass produces a distinct result.
    CHECK(out_nearest != out_bilinear);
    CHECK(out_sharp != out_nearest && out_sharp != out_bilinear);
    CHECK(out_bicubic != out_nearest && out_bicubic != out_bilinear && out_bicubic != out_sharp);

    // Game-frame capture stays completely unfiltered across every output scaling filter.
    CHECK(game_nearest == base_game);
    CHECK(game_bilinear == base_game);
    CHECK(game_sharp == base_game);
    CHECK(game_bicubic == base_game);
}

void UploadDiagonalEdgeFrame()
{
    constexpr int kW = 320;
    constexpr int kH = 240;
    std::vector<std::uint16_t> frame(static_cast<std::size_t>(kW) * static_cast<std::size_t>(kH),
                                     Rgb5551(2U, 2U, 2U));
    for (int y = 0; y < kH; ++y)
    {
        for (int x = 0; x < kW; ++x)
        {
            if (x > y + 40)
            {
                frame[GridIdx(x, y, kW)] = Rgb5551(30U, 30U, 30U);
            }
        }
    }
    RECT rect{0, 0, kW, kH};
    LoadImage(&rect, reinterpret_cast<std::uint32_t*>(frame.data()));
    DrawSync(0);
    DISPENV disp{};
    SetDefDispEnv(&disp, 0, 0, kW, kH);
    PutDispEnv(&disp);
    SetDispMask(1);
}

void TestPostFilterChainAndLazyMemory()
{
    BeginCanvas(1U);
    frontend::SetOutputFilter(static_cast<int>(frontend::OutputFilter::Nearest));
    frontend::SetPostFilter(static_cast<int>(frontend::PostFilter::None));
    frontend::SetAspectMode(static_cast<int>(frontend::AspectMode::Stretch));
    UploadDiagonalEdgeFrame();

    constexpr int kOutW = 640;
    constexpr int kOutH = 480;
    int gw = 0;
    int gh = 0;
    const auto base_game = CaptureFrameVec(gw, gh);
    const auto out_none = CapturePresentVec(kOutW, kOutH);
    const std::uint64_t bytes_off = frontend::GetVideoStats().vram_used_bytes;

    frontend::SetPostFilter(static_cast<int>(frontend::PostFilter::Fxaa));
    const auto out_fxaa = CapturePresentVec(kOutW, kOutH);
    const std::uint64_t bytes_fxaa = frontend::GetVideoStats().vram_used_bytes;
    CHECK(out_fxaa != out_none);
    CHECK(bytes_fxaa > bytes_off);
    CHECK(CaptureFrameVec(gw, gh) == base_game);

    frontend::SetPostFilter(static_cast<int>(frontend::PostFilter::Crt));
    const auto out_crt = CapturePresentVec(kOutW, kOutH);
    const std::uint64_t bytes_crt = frontend::GetVideoStats().vram_used_bytes;
    CHECK(out_crt != out_none && out_crt != out_fxaa);
    CHECK(bytes_crt > bytes_off);
    CHECK(CaptureFrameVec(gw, gh) == base_game);

    frontend::SetPostFilter(static_cast<int>(frontend::PostFilter::FxaaCrt));
    const auto out_both = CapturePresentVec(kOutW, kOutH);
    const std::uint64_t bytes_both = frontend::GetVideoStats().vram_used_bytes;
    CHECK(out_both != out_none && out_both != out_fxaa && out_both != out_crt);
    CHECK(bytes_both > bytes_crt);
    CHECK(CaptureFrameVec(gw, gh) == base_game);

    // Deselecting releases every post-filter target and returns GPU memory to exact baseline.
    frontend::SetPostFilter(static_cast<int>(frontend::PostFilter::None));
    CHECK(frontend::GetVideoStats().vram_used_bytes == bytes_off);
    CHECK(CapturePresentVec(kOutW, kOutH) == out_none);

    frontend::SetOutputFilter(static_cast<int>(frontend::OutputFilter::SharpBilinear));
    frontend::SetAspectMode(static_cast<int>(frontend::AspectMode::FourThree));
}

void EmitWidescreenTestScene()
{
    DRAWENV draw{};
    SetDefDrawEnv(&draw, 0, 0, 320, 240);
    draw.isbg = 1;
    draw.r0 = 0;
    draw.g0 = 0;
    draw.b0 = 0;
    PutDrawEnv(&draw);
    DISPENV disp{};
    SetDefDispEnv(&disp, 0, 0, 320, 240);
    PutDispEnv(&disp);
    SetDispMask(1);

    auto emit_tile =
        [](int x, int y, int w, int h, std::uint8_t r, std::uint8_t g, std::uint8_t b, bool semi)
    {
        auto* t = AllocPrim<TILE>();
        SetTile(t);
        SetSemiTrans(t, semi ? 1 : 0);
        t->x0 = static_cast<std::int16_t>(x);
        t->y0 = static_cast<std::int16_t>(y);
        t->w = static_cast<std::int16_t>(w);
        t->h = static_cast<std::int16_t>(h);
        t->r0 = r;
        t->g0 = g;
        t->b0 = b;
        SubmitPrim(t);
    };
    // Left extra-column marker, right extra-column marker, centred UI marker, fullscreen dim fade.
    emit_tile(-40, 20, 20, 20, 240U, 0U, 0U, false);
    emit_tile(330, 20, 20, 20, 0U, 0U, 240U, false);
    emit_tile(10, 100, 20, 20, 0U, 240U, 0U, false);
    emit_tile(0, 0, 320, 240, 64U, 64U, 64U, true);
    DrawSync(0);
}

void CheckWidescreenFramePixels(const std::vector<unsigned char>& wide_rgb, int cw, int extra)
{
    const auto px_at = [&](int x, int y)
    {
        const std::size_t off = (static_cast<std::size_t>(y) * static_cast<std::size_t>(cw) +
                                 static_cast<std::size_t>(x)) *
                                3U;
        return std::array<unsigned char, 3>{wide_rgb[off], wide_rgb[off + 1U], wide_rgb[off + 2U]};
    };
    const auto left_red = px_at(extra - 30, 30);
    const auto right_blue = px_at(extra + 340, 30);
    const auto center_green = px_at(extra + 20, 110);
    const auto left_fade = px_at(4, 200);
    const auto right_fade = px_at(cw - 5, 200);
    CHECK(left_red[0] > 120U && left_red[2] < 60U);
    CHECK(right_blue[2] > 120U && right_blue[0] < 60U);
    CHECK(center_green[1] > 120U && center_green[0] < 60U);
    CHECK(left_fade[0] > 16U && left_fade[1] > 16U && left_fade[2] > 16U);
    CHECK(right_fade[0] == left_fade[0] && right_fade[1] == left_fade[1] &&
          right_fade[2] == left_fade[2]);
}

void TestWidescreenViewportGeometry()
{
    constexpr float kBaseAspect = 4.0F / 3.0F;
    CHECK(frontend::ResolveWidescreenExtraCols(1280, 800, kBaseAspect) == 32);
    CHECK(frontend::ResolveWidescreenExtraCols(1920, 1080, kBaseAspect) == 53);
    CHECK(frontend::ResolveWidescreenExtraCols(2160, 1080, kBaseAspect) == 80);
    CHECK(frontend::ResolveWidescreenExtraCols(3440, 1440, kBaseAspect) == 120);
    CHECK(frontend::ResolveWidescreenExtraCols(1024, 768, kBaseAspect) == 0);
    CHECK(frontend::ResolveWidescreenExtraCols(1080, 2400, kBaseAspect) == 0);
    CHECK(frontend::ResolveWidescreenExtraCols(0, 0, kBaseAspect) == 0);
    CHECK(frontend::ResolveWidescreenExtraCols(1920, 1080, 0.0F) == 0);
    constexpr frontend::PresentRect kSafe{20, 10, 760, 420};
    constexpr frontend::PresentRect kScaledSafe{40, 20, 1520, 840};
    CHECK(frontend::MapSafeAreaToDrawable(kSafe, 800, 450, 1600, 900) == kScaledSafe);
}

void TestWidescreenWideTargetAndSnapshot()
{
    constexpr int kExtra16x9 = 54;
    constexpr int kWideW = 320 + (2 * kExtra16x9);
    constexpr int kDispH = 240;
    constexpr std::size_t kSentinelPixels = std::size_t{16U} * std::size_t{16U};

    BeginCanvas(1U);
    frontend::SetWidescreenExtraCols(0);
    const std::uint64_t bytes_off = frontend::GetVideoStats().vram_used_bytes;

    std::vector<std::uint16_t> sentinel(kSentinelPixels, Rgb5551(31U, 0U, 31U));
    RECT tex_r{320, 0, 16, 16};
    LoadImage(&tex_r, reinterpret_cast<std::uint32_t*>(sentinel.data()));
    EmitWidescreenTestScene();

    std::vector<std::uint8_t> vram_43;
    std::vector<std::uint8_t> gpu_43;
    CHECK(frontend::CaptureVramAndGpuSnapshot(vram_43, gpu_43));
    CHECK(frontend::GetVideoStats().vram_used_bytes == bytes_off);

    frontend::SetWidescreenExtraCols(kExtra16x9);
    CHECK(frontend::GetWidescreenExtraCols() == kExtra16x9);
    EmitWidescreenTestScene();
    CHECK(frontend::GetVideoStats().vram_used_bytes > bytes_off);

    int cw = 0;
    int ch = 0;
    const auto wide_rgb = CaptureFrameVec(cw, ch);
    CHECK(cw == kWideW && ch == kDispH);
    CheckWidescreenFramePixels(wide_rgb, cw, kExtra16x9);

    std::vector<std::uint8_t> vram_wide;
    std::vector<std::uint8_t> gpu_wide;
    CHECK(frontend::CaptureVramAndGpuSnapshot(vram_wide, gpu_wide));
    CHECK(vram_wide == vram_43 && gpu_wide == gpu_43);
    CHECK(frontend::RestoreVramAndGpuSnapshot(vram_43, gpu_43));

    frontend::SetWidescreenExtraCols(0);
    CHECK(frontend::GetWidescreenExtraCols() == 0);
    CHECK(frontend::GetVideoStats().vram_used_bytes == bytes_off);
}

void TestWidescreenReleases43Targets()
{
    constexpr int kExtra16x9 = 54;
    constexpr unsigned kScale4 = 4U;
    BeginCanvas(kScale4);
    frontend::SetWidescreenExtraCols(0);
    const std::uint64_t bytes_43_4x = frontend::GetVideoStats().vram_used_bytes;
    frontend::SetWidescreenMode(kExtra16x9, false);
    CHECK(frontend::GetWidescreenExtraCols() == 0);
    frontend::PresentDisplay(true);
    CHECK(frontend::GetWidescreenExtraCols() == kExtra16x9);
    EmitWidescreenTestScene();
    const std::uint64_t bytes_wide_4x = frontend::GetVideoStats().vram_used_bytes;
    CHECK(bytes_wide_4x < bytes_43_4x);
    frontend::SetWidescreenMode(0, false);
    CHECK(frontend::GetWidescreenExtraCols() == kExtra16x9);
    frontend::PresentDisplay(true);
    CHECK(frontend::GetWidescreenExtraCols() == 0);
    CHECK(frontend::GetVideoStats().vram_used_bytes == bytes_43_4x);
    frontend::SetInternalResolution(1U);
}

void TestTexUpscaleAlgorithm()
{
    constexpr int kW = 8;
    constexpr int kH = 8;
    constexpr std::uint32_t kRedStp = 0xFF0000FFU;
    constexpr std::uint32_t kBlueOpaque = 0x00FF0000U;
    std::vector<std::uint32_t> src(static_cast<std::size_t>(kW * kH), 0U);
    for (int y = 0; y < kH; ++y)
    {
        for (int x = 0; x < kW; ++x)
        {
            const std::size_t idx = (static_cast<std::size_t>(y) * static_cast<std::size_t>(kW)) +
                                    static_cast<std::size_t>(x);
            src[idx] = (x >= y) ? kRedStp : 0U;
        }
    }
    const frontend::TexWindowParams no_win{};
    const auto wu = static_cast<std::size_t>(kW);
    const auto hu = static_cast<std::size_t>(kH);
    std::vector<std::uint32_t> out2(wu * 2U * hu * 2U, 0U);
    frontend::UpscaleTextureRgba(src, kW, kH, 2, no_win, out2);
    for (std::uint32_t px : out2)
    {
        CHECK(px == 0U || px == kRedStp);
    }

    std::vector<std::uint32_t> out4(wu * 4U * hu * 4U, 0U);
    frontend::UpscaleTextureRgba(src, kW, kH, 4, no_win, out4);
    for (std::uint32_t px : out4)
    {
        CHECK(px == 0U || px == kRedStp);
    }
    // Check diagonal smoothing: at (3,3) center is red, left/bottom are transparent;
    // bottom-left sub-pixel of (3,3) at 4x is smoothed to transparent.
    const std::size_t bl_sub = (std::size_t{15U} * wu * 4U) + std::size_t{12U};
    CHECK(out4[bl_sub] == 0U);

    // Check texture window periodic wrap smooths a diagonal crossing the x=7 -> x=0 seam.
    std::vector<std::uint32_t> win_src(wu * hu, kBlueOpaque);
    win_src[wu - 1U] = kRedStp; // (7, 0)
    win_src[wu] = kRedStp; // (0, 1)
    win_src[(2U * wu) + 1U] = kRedStp; // (1, 2)
    win_src[((hu - 1U) * wu) + 6U] = kRedStp; // (6, 7)
    const frontend::TexWindowParams wrapped{0x07U, 0x07U, 0U, 0U, 0, 0, true};
    std::vector<std::uint32_t> clamp_out(wu * 2U * hu * 2U, 0U);
    std::vector<std::uint32_t> win_out(wu * 2U * hu * 2U, 0U);
    frontend::UpscaleTextureRgba(win_src, kW, kH, 2, no_win, clamp_out);
    frontend::UpscaleTextureRgba(win_src, kW, kH, 2, wrapped, win_out);
    const std::size_t bl_at_origin = wu * 2U; // (x=0, y=1) in 2x
    CHECK(clamp_out[bl_at_origin] == kBlueOpaque);
    CHECK(win_out[bl_at_origin] != kBlueOpaque);
}

void EmitTexScaleDiagSprite(std::uint16_t clut)
{
    constexpr int kDispW = 128;
    constexpr int kDispH = 128;
    RECT fb{0, 0, kDispW, kDispH};
    ClearImage(&fb, 0, 0, 0);
    auto* dr = AllocPrim<DR_TPAGE>();
    setDrawTPage(dr, 0, 0, getTPage(0, 0, 320, 0));
    SubmitPrim(dr);
    auto* sp = AllocPrim<SPRT>();
    setSprt(sp);
    setShadeTex(sp, 1);
    sp->x0 = 16;
    sp->y0 = 16;
    sp->w = 32;
    sp->h = 32;
    sp->u0 = 0;
    sp->v0 = 0;
    sp->clut = clut;
    SubmitPrim(sp);
    DrawSync(0);
}

void UploadDiag4bppPageAndCluts(std::uint16_t& clut_a, std::uint16_t& clut_b)
{
    constexpr int kTexWordsW = 16;
    constexpr int kTexH = 64;
    std::vector<std::uint16_t> words(static_cast<std::size_t>(kTexWordsW * kTexH), 0U);
    for (int y = 0; y < kTexH; ++y)
    {
        for (int x = 0; x < kTexWordsW * 4; ++x)
        {
            const std::uint16_t idx = (x >= y) ? 1U : 2U;
            const std::size_t widx =
                (static_cast<std::size_t>(y) * static_cast<std::size_t>(kTexWordsW)) +
                static_cast<std::size_t>(x >> 2);
            words[widx] |= static_cast<std::uint16_t>(idx << static_cast<unsigned>((x & 3) * 4));
        }
    }
    RECT tex_r{320, 0, kTexWordsW, kTexH};
    LoadImage(&tex_r, reinterpret_cast<std::uint32_t*>(words.data()));

    std::array<std::uint16_t, 16> pal_a{};
    pal_a[1] = Rgb5551(31U, 4U, 4U);
    pal_a[2] = Rgb5551(4U, 4U, 31U);
    RECT pal_a_r{0, 480, 16, 1};
    LoadImage(&pal_a_r, reinterpret_cast<std::uint32_t*>(pal_a.data()));

    std::array<std::uint16_t, 16> pal_b{};
    pal_b[1] = Rgb5551(4U, 31U, 4U);
    pal_b[2] = Rgb5551(31U, 31U, 4U);
    RECT pal_b_r{16, 480, 16, 1};
    LoadImage(&pal_b_r, reinterpret_cast<std::uint32_t*>(pal_b.data()));

    clut_a = getClut(0, 480);
    clut_b = getClut(16, 480);
}

void TestTexScaleEviction(std::uint16_t clut_a, std::uint16_t clut_b)
{
    const std::uint64_t saved_budget = frontend::GetTextureScaleCacheBudgetBytes();
    constexpr std::uint64_t kTinyBudget = 256ULL * 1024ULL;
    frontend::SetTextureScaleCacheBudgetBytes(kTinyBudget);
    frontend::SetTextureScale(4);
    EmitTexScaleDiagSprite(clut_a);
    EmitTexScaleDiagSprite(clut_b);
    const frontend::VideoStats st = frontend::GetVideoStats();
    CHECK(st.tex_scale_evictions >= 1U);
    CHECK(st.tex_scale_cache_bytes <= kTinyBudget);
    frontend::SetTextureScale(0);
    frontend::SetTextureScaleCacheBudgetBytes(saved_budget);
}

void TestTextureScalingCacheAndInvariance()
{
    BeginCanvas(4U);
    frontend::SetTextureScale(0);
    const std::uint64_t bytes_off = frontend::GetVideoStats().vram_used_bytes;
    CHECK(frontend::GetVideoStats().tex_scale_cache_bytes == 0U);

    std::uint16_t clut_a = 0U;
    std::uint16_t clut_b = 0U;
    UploadDiag4bppPageAndCluts(clut_a, clut_b);

    EmitTexScaleDiagSprite(clut_a);
    std::vector<std::uint8_t> vram_off;
    std::vector<std::uint8_t> gpu_off;
    CHECK(frontend::CaptureVramAndGpuSnapshot(vram_off, gpu_off));
    int w_off = 0;
    int h_off = 0;
    const auto rgb_off = CaptureFrameVec(w_off, h_off);

    frontend::SetTextureScale(4);
    EmitTexScaleDiagSprite(clut_a);
    const frontend::VideoStats st1 = frontend::GetVideoStats();
    CHECK(st1.tex_scale_cache_misses == 1U && st1.tex_scale_cache_bytes > 0U);
    CHECK(st1.vram_used_bytes > bytes_off);

    std::vector<std::uint8_t> vram_4x;
    std::vector<std::uint8_t> gpu_4x;
    CHECK(frontend::CaptureVramAndGpuSnapshot(vram_4x, gpu_4x));
    CHECK(vram_4x == vram_off && gpu_4x == gpu_off);
    int w_4x = 0;
    int h_4x = 0;
    const auto rgb_4x = CaptureFrameVec(w_4x, h_4x);
    CHECK(w_4x == w_off && h_4x == h_off && rgb_4x != rgb_off);

    EmitTexScaleDiagSprite(clut_a);
    const frontend::VideoStats st2 = frontend::GetVideoStats();
    CHECK(st2.tex_scale_cache_misses == 1U && st2.tex_scale_cache_hits > st1.tex_scale_cache_hits);

    EmitTexScaleDiagSprite(clut_b);
    CHECK(frontend::GetVideoStats().tex_scale_cache_misses == 2U);

    TestTexScaleEviction(clut_a, clut_b);
    CHECK(frontend::GetVideoStats().tex_scale_cache_bytes == 0U);
    CHECK(frontend::GetVideoStats().vram_used_bytes == bytes_off);
}

void TestExtendedTexScaleAlgorithms()
{
    constexpr int kW = 8;
    constexpr int kH = 8;
    std::vector<std::uint32_t> src(static_cast<std::size_t>(kW) * kH, 0U);
    for (int y = 0; y < kH; ++y)
    {
        for (int x = 0; x < kW; ++x)
        {
            if (x == y)
            {
                src[GridIdx(x, y, kW)] = 0xFF20E040U;
            }
            else if (x > y)
            {
                src[GridIdx(x, y, kW)] = 0x00E04020U;
            }
        }
    }
    const frontend::TexWindowParams no_twin{};
    std::array<std::vector<std::uint32_t>, 4> out2{};
    std::array<std::vector<std::uint32_t>, 4> out4{};
    for (int a = 0; a < 4; ++a)
    {
        const auto algo = static_cast<frontend::TextureScaleAlgo>(a);
        const auto w2 = static_cast<std::size_t>(kW) * 2U;
        const auto h2 = static_cast<std::size_t>(kH) * 2U;
        const auto w4 = static_cast<std::size_t>(kW) * 4U;
        const auto h4 = static_cast<std::size_t>(kH) * 4U;
        out2[static_cast<std::size_t>(a)].assign(w2 * h2, 0U);
        out4[static_cast<std::size_t>(a)].assign(w4 * h4, 0U);
        frontend::UpscaleTextureRgba(src, kW, kH, 2, no_twin, out2[static_cast<std::size_t>(a)],
                                     algo);
        frontend::UpscaleTextureRgba(src, kW, kH, 4, no_twin, out4[static_cast<std::size_t>(a)],
                                     algo);
        CHECK(out2[static_cast<std::size_t>(a)][GridIdx(0, (kH * 2) - 1, kW * 2)] == 0U);
        CHECK(out4[static_cast<std::size_t>(a)][GridIdx(0, (kH * 4) - 1, kW * 4)] == 0U);
    }
    CHECK(out2[0] != out2[1] && out2[1] != out2[2] && out2[1] != out2[3]);
    CHECK(out4[0] != out4[1] && out4[1] != out4[2] && out4[2] != out4[3]);
}

void TestExtendedOutputAndPostMethods()
{
    BeginCanvas(1U);
    frontend::SetOutputFilter(static_cast<int>(frontend::OutputFilter::Nearest));
    frontend::SetPostFilter(static_cast<int>(frontend::PostFilter::None));
    frontend::SetAspectMode(static_cast<int>(frontend::AspectMode::Stretch));
    UploadDiagonalEdgeFrame();

    constexpr int kOutW = 800;
    constexpr int kOutH = 600;
    const auto base = CapturePresentVec(kOutW, kOutH);
    const std::uint64_t bytes_off = frontend::GetVideoStats().vram_used_bytes;

    for (const frontend::OutputFilter of :
         {frontend::OutputFilter::PixelArtAA, frontend::OutputFilter::Lanczos,
          frontend::OutputFilter::Cas, frontend::OutputFilter::Fsr1})
    {
        frontend::SetOutputFilter(static_cast<int>(of));
        CHECK(CapturePresentVec(kOutW, kOutH) != base);
    }
    frontend::SetOutputFilter(static_cast<int>(frontend::OutputFilter::Nearest));
    CHECK(frontend::GetVideoStats().vram_used_bytes == bytes_off);

    for (const frontend::PostFilter pf :
         {frontend::PostFilter::Smaa, frontend::PostFilter::CrtHeavy, frontend::PostFilter::Ntsc,
          frontend::PostFilter::Lcd, frontend::PostFilter::SmaaCrt,
          frontend::PostFilter::SmaaCrtHeavy})
    {
        frontend::SetPostFilter(static_cast<int>(pf));
        const auto img = CapturePresentVec(kOutW, kOutH);
        CHECK(img != base);
        CHECK(frontend::GetVideoStats().vram_used_bytes > bytes_off);
    }
    frontend::SetPostFilter(static_cast<int>(frontend::PostFilter::None));
    CHECK(frontend::GetVideoStats().vram_used_bytes == bytes_off);

    frontend::SetDitherMode(static_cast<int>(frontend::DitherMode::Deband));
    (void)CapturePresentVec(kOutW, kOutH);
    frontend::SetDitherMode(static_cast<int>(frontend::DitherMode::Auto));
    CHECK(frontend::GetVideoStats().vram_used_bytes == bytes_off);

    frontend::SetOutputFilter(static_cast<int>(frontend::OutputFilter::SharpBilinear));
    frontend::SetAspectMode(static_cast<int>(frontend::AspectMode::FourThree));
}

void EmitDiagGouraudPoly()
{
    constexpr std::int16_t kP4 = 4;
    constexpr std::int16_t kP12 = 12;
    constexpr std::int16_t kP16 = 16;
    constexpr std::int16_t kP58 = 58;
    constexpr std::uint8_t kHi = 240U;
    constexpr std::uint8_t kLo = 40U;
    auto* p = AllocPrim<POLY_G3>();
    SetPolyG3(p);
    p->x0 = kP4;
    p->y0 = kP4;
    p->r0 = kHi;
    p->g0 = kLo;
    p->b0 = kLo;
    p->x1 = kP58;
    p->y1 = kP12;
    p->r1 = kLo;
    p->g1 = kHi;
    p->b1 = kLo;
    p->x2 = kP16;
    p->y2 = kP58;
    p->r2 = kLo;
    p->g2 = kLo;
    p->b2 = kHi;
    SubmitPrim(p);
    DrawSync(0);
}

void TestAaAndCanonicalVramInvariance()
{
    BeginCanvas(1U);
    frontend::SetAntiAliasMode(static_cast<int>(frontend::AntiAliasMode::Off));
    frontend::SetColor24Bit(false);
    frontend::SetDitherMode(static_cast<int>(frontend::DitherMode::Auto));
    frontend::SetTextureFilter(static_cast<int>(frontend::TextureFilter::Nearest));
    frontend::SetTextureScale(0);
    const std::uint64_t bytes_off = frontend::GetVideoStats().vram_used_bytes;

    EmitDiagGouraudPoly();
    std::vector<std::uint8_t> vram_base;
    std::vector<std::uint8_t> gpu_base;
    CHECK(frontend::CaptureVramAndGpuSnapshot(vram_base, gpu_base));

    for (const frontend::AntiAliasMode aa :
         {frontend::AntiAliasMode::Msaa2x, frontend::AntiAliasMode::Msaa4x,
          frontend::AntiAliasMode::Ssaa2x})
    {
        BeginCanvas(1U);
        frontend::SetAntiAliasMode(static_cast<int>(aa));
        frontend::SetColor24Bit(true);
        frontend::SetDitherMode(static_cast<int>(frontend::DitherMode::Deband));
        frontend::SetTextureFilter(static_cast<int>(frontend::TextureFilter::PixelArtAA));
        frontend::SetTextureScaleAlgo(static_cast<int>(frontend::TextureScaleAlgo::Mmpx));
        frontend::SetTextureScale(2);
        EmitDiagGouraudPoly();
        std::vector<std::uint8_t> vram_cur;
        std::vector<std::uint8_t> gpu_cur;
        CHECK(frontend::CaptureVramAndGpuSnapshot(vram_cur, gpu_cur));
        CHECK(vram_cur == vram_base && gpu_cur == gpu_base);
    }

    frontend::SetAntiAliasMode(static_cast<int>(frontend::AntiAliasMode::Off));
    frontend::SetColor24Bit(false);
    frontend::SetDitherMode(static_cast<int>(frontend::DitherMode::Auto));
    frontend::SetTextureFilter(static_cast<int>(frontend::TextureFilter::Nearest));
    frontend::SetTextureScale(0);
    frontend::SetTextureScaleAlgo(0);
    CHECK(frontend::GetVideoStats().vram_used_bytes == bytes_off);
}

void UploadBorderedSpriteAtlas()
{
    constexpr int kTexX = 512;
    constexpr int kTexY = 0;
    constexpr int kAtlasW = 24;
    constexpr int kAtlasH = 24;
    constexpr int kSpriteSpan = 16;
    constexpr int kInnerLo = 4;
    constexpr int kInnerHi = 12;
    constexpr std::uint16_t kBrightCyan = 0x7FE0U;
    constexpr std::uint16_t kWarmOrange = 0x021FU;
    std::vector<std::uint16_t> atlas(static_cast<std::size_t>(kAtlasW) * kAtlasH, kBrightCyan);
    for (int y = 0; y < kSpriteSpan; ++y)
    {
        for (int x = 0; x < kSpriteSpan; ++x)
        {
            const bool inside = x >= kInnerLo && x < kInnerHi && y >= kInnerLo && y < kInnerHi;
            atlas[GridIdx(x, y, kAtlasW)] = inside ? kWarmOrange : 0U;
        }
    }
    RECT rc{kTexX, kTexY, kAtlasW, kAtlasH};
    LoadImage(&rc, reinterpret_cast<std::uint32_t*>(atlas.data()));
    DrawSync(0);
}

void TestSpriteMsaaNoEdgeBoxArtifact()
{
    constexpr unsigned kScale4 = 4U;
    constexpr int kTexX = 512;
    constexpr int kQuadX = 32;
    constexpr int kQuadY = 32;
    constexpr int kSpan = 16;
    constexpr std::uint8_t kNeutral = 128U;
    constexpr int kCyanBThresh = 120;
    BeginCanvas(kScale4);
    frontend::SetAntiAliasMode(static_cast<int>(frontend::AntiAliasMode::Msaa4x));
    UploadBorderedSpriteAtlas();
    auto* q = AllocPrim<POLY_FT4>();
    SetPolyFT4(q);
    q->r0 = q->g0 = q->b0 = kNeutral;
    q->tpage = GetTPage(2, 0, kTexX, 0);
    q->x0 = q->x2 = kQuadX;
    q->x1 = q->x3 = kQuadX + kSpan;
    q->y0 = q->y1 = kQuadY;
    q->y2 = q->y3 = kQuadY + kSpan;
    q->u0 = q->u2 = 0;
    q->u1 = q->u3 = kSpan;
    q->v0 = q->v1 = 0;
    q->v2 = q->v3 = kSpan;
    SubmitPrim(q);
    DrawSync(0);
    int w = 0;
    int h = 0;
    const auto rgb = CaptureFrameVec(w, h);
    int cyan_leaks = 0;
    const int s = static_cast<int>(kScale4);
    for (int y = (kQuadY - 1) * s; y <= (kQuadY + kSpan + 1) * s; ++y)
    {
        for (int x = (kQuadX - 1) * s; x <= (kQuadX + kSpan + 1) * s; ++x)
        {
            const std::size_t off = (static_cast<std::size_t>(y) * static_cast<std::size_t>(w) +
                                     static_cast<std::size_t>(x)) *
                                    3U;
            if (rgb[off + 2U] > kCyanBThresh)
            {
                ++cyan_leaks;
            }
        }
    }
    CHECK(cyan_leaks == 0);
    frontend::SetAntiAliasMode(static_cast<int>(frontend::AntiAliasMode::Off));
}

void TestTexUpscaleTransparentAndEdgeRules()
{
    constexpr int kSize = 6;
    constexpr std::size_t kOut2Pixels = static_cast<std::size_t>(kSize) * 2U * kSize * 2U;
    constexpr std::uint32_t kBrown = 0x00284068U;
    constexpr std::uint32_t kCyan = 0x00E0E020U;
    constexpr std::uint32_t kOpaqueBlack = 0xFF000000U;
    const frontend::TexWindowParams no_twin{};

    std::vector<std::uint32_t> src(static_cast<std::size_t>(kSize) * kSize, 0U);
    src[GridIdx(3, 2, kSize)] = kBrown;
    src[GridIdx(2, 3, kSize)] = kCyan;
    src[GridIdx(3, 3, kSize)] = kBrown;
    std::vector<std::uint32_t> dst(kOut2Pixels, 0U);
    for (const frontend::TextureScaleAlgo algo :
         {frontend::TextureScaleAlgo::Xbrz, frontend::TextureScaleAlgo::ScaleFx})
    {
        frontend::UpscaleTextureRgba(src, kSize, kSize, 2, no_twin, dst, algo);
        CHECK(dst[GridIdx(5, 5, kSize * 2)] == 0U);
    }

    std::vector<std::uint32_t> edge(static_cast<std::size_t>(kSize) * kSize, kOpaqueBlack);
    for (int y = 0; y < kSize; ++y)
    {
        for (int x = 3; x < kSize; ++x)
        {
            edge[GridIdx(x, y, kSize)] = kBrown;
        }
    }
    frontend::UpscaleTextureRgba(edge, kSize, kSize, 2, no_twin, dst,
                                 frontend::TextureScaleAlgo::Hqx);
    CHECK(dst[GridIdx(5, 4, kSize * 2)] == kOpaqueBlack);
    CHECK(dst[GridIdx(5, 5, kSize * 2)] == kOpaqueBlack);
}

void TestForcedDitherSkipsRects()
{
    constexpr std::uint8_t kMidColor = 132U;
    constexpr int kRectX = 40;
    constexpr int kRectY = 40;
    constexpr int kRectSize = 16;
    BeginCanvas(1U);
    frontend::SetDitherMode(static_cast<int>(frontend::DitherMode::On));
    auto* tile = AllocPrim<TILE>();
    SetTile(tile);
    tile->r0 = tile->g0 = tile->b0 = kMidColor;
    tile->x0 = kRectX;
    tile->y0 = kRectY;
    tile->w = kRectSize;
    tile->h = kRectSize;
    SubmitPrim(tile);
    DrawSync(0);
    int w = 0;
    int h = 0;
    const auto rgb = CaptureFrameVec(w, h);
    const std::size_t base_off =
        (static_cast<std::size_t>(kRectY) * static_cast<std::size_t>(w) + kRectX) * 3U;
    bool uniform_rect = true;
    for (int y = kRectY; y < kRectY + kRectSize; ++y)
    {
        for (int x = kRectX; x < kRectX + kRectSize; ++x)
        {
            const std::size_t off = (static_cast<std::size_t>(y) * static_cast<std::size_t>(w) +
                                     static_cast<std::size_t>(x)) *
                                    3U;
            if (rgb[off] != rgb[base_off] || rgb[off + 1U] != rgb[base_off + 1U] ||
                rgb[off + 2U] != rgb[base_off + 2U])
            {
                uniform_rect = false;
            }
        }
    }
    CHECK(uniform_rect);
    frontend::SetDitherMode(static_cast<int>(frontend::DitherMode::Auto));
}

void TestWidescreenDitherPhaseMatches4x3()
{
    constexpr int kWideExtraCols = 54;
    constexpr int kDispW = 320;
    constexpr int kDispH = 240;
    auto setup_scene = []()
    {
        BeginCanvas(2U);
        DRAWENV draw{};
        SetDefDrawEnv(&draw, 0, 0, kDispW, kDispH);
        draw.dtd = 1U;
        draw.isbg = 1U;
        PutDrawEnv(&draw);
        DISPENV disp{};
        SetDefDispEnv(&disp, 0, 0, kDispW, kDispH);
        PutDispEnv(&disp);
        frontend::SetDitherMode(static_cast<int>(frontend::DitherMode::On));
        EmitDiagGouraudPoly();
    };
    frontend::SetWidescreenExtraCols(0);
    setup_scene();
    int w43 = 0;
    int h43 = 0;
    const auto img43 = CaptureFrameVec(w43, h43);
    frontend::SetWidescreenExtraCols(kWideExtraCols);
    setup_scene();
    int w169 = 0;
    int h169 = 0;
    const auto img169 = CaptureFrameVec(w169, h169);
    const int x_pad = (w169 - w43) / 2;
    bool center_match = (h169 == h43) && (x_pad > 0);
    for (int y = 0; y < h43 && center_match; ++y)
    {
        const std::size_t row43 = static_cast<std::size_t>(y) * static_cast<std::size_t>(w43) * 3U;
        const std::size_t row169 = (static_cast<std::size_t>(y) * static_cast<std::size_t>(w169) +
                                    static_cast<std::size_t>(x_pad)) *
                                   3U;
        center_match = std::memcmp(img43.data() + row43, img169.data() + row169,
                                   static_cast<std::size_t>(w43) * 3U) == 0;
    }
    CHECK(center_match);
    frontend::SetWidescreenExtraCols(0);
    frontend::SetDitherMode(static_cast<int>(frontend::DitherMode::Auto));
}

double MeasureGreenLocalDiffSum(const std::vector<unsigned char>& rgb, int w, int x0, int y0,
                                int x1, int y1) noexcept
{
    double sum = 0.0;
    for (int y = y0; y < y1; ++y)
    {
        for (int x = x0; x < x1; ++x)
        {
            const std::size_t c = (static_cast<std::size_t>(y) * static_cast<std::size_t>(w) +
                                   static_cast<std::size_t>(x)) *
                                  3U;
            const std::size_t r = c + 3U;
            const std::size_t d = c + (static_cast<std::size_t>(w) * 3U);
            const double dx = static_cast<double>(rgb[c + 1U]) - static_cast<double>(rgb[r + 1U]);
            const double dy = static_cast<double>(rgb[c + 1U]) - static_cast<double>(rgb[d + 1U]);
            sum += (dx * dx) + (dy * dy);
        }
    }
    return sum;
}

void TestDebandReducesDitherVariance()
{
    constexpr int kOutW = 256;
    constexpr int kOutH = 256;
    constexpr int kRoiLo = 32;
    constexpr int kRoiHi = 192;
    constexpr std::uint8_t kLoG = 120U;
    constexpr std::uint8_t kHiG = 128U;
    BeginCanvas(1U, true);
    frontend::SetOutputFilter(static_cast<int>(frontend::OutputFilter::Nearest));
    frontend::SetPostFilter(static_cast<int>(frontend::PostFilter::None));
    frontend::SetAspectMode(static_cast<int>(frontend::AspectMode::Stretch));
    frontend::SetDitherMode(static_cast<int>(frontend::DitherMode::Auto));
    auto* g = AllocPrim<POLY_G4>();
    SetPolyG4(g);
    g->x0 = g->x2 = 0;
    g->x1 = g->x3 = kCanvasSize;
    g->y0 = g->y1 = 0;
    g->y2 = g->y3 = kCanvasSize;
    g->r0 = g->r1 = g->r2 = g->r3 = 0U;
    g->b0 = g->b1 = g->b2 = g->b3 = 0U;
    g->g0 = g->g2 = kLoG;
    g->g1 = g->g3 = kHiG;
    SubmitPrim(g);
    DrawSync(0);

    const auto img_auto = CapturePresentVec(kOutW, kOutH);
    const double var_auto =
        MeasureGreenLocalDiffSum(img_auto, kOutW, kRoiLo, kRoiLo, kRoiHi, kRoiHi);
    frontend::SetDitherMode(static_cast<int>(frontend::DitherMode::Deband));
    const auto img_deband = CapturePresentVec(kOutW, kOutH);
    const double var_deband =
        MeasureGreenLocalDiffSum(img_deband, kOutW, kRoiLo, kRoiLo, kRoiHi, kRoiHi);
    CHECK(var_auto > 0.0 && var_deband * 2.0 < var_auto);
}

void TestMmpxScratchMatchesOwned()
{
    constexpr int kW = 8;
    constexpr int kH = 8;
    constexpr int kScale4 = 4;
    constexpr std::size_t kScale4U = 4U;
    constexpr std::size_t kScale2U = 2U;
    constexpr std::uint32_t kRedStp = 0xFF0000FFU;
    std::vector<std::uint32_t> src(static_cast<std::size_t>(kW * kH), 0U);
    for (int y = 0; y < kH; ++y)
    {
        for (int x = 0; x < kW; ++x)
        {
            if (x >= y)
            {
                src[(static_cast<std::size_t>(y) * static_cast<std::size_t>(kW)) +
                    static_cast<std::size_t>(x)] = kRedStp;
            }
        }
    }
    const frontend::TexWindowParams no_win{};
    const auto wu = static_cast<std::size_t>(kW);
    const auto hu = static_cast<std::size_t>(kH);
    std::vector<std::uint32_t> mmpx_owned(wu * kScale4U * hu * kScale4U, 0U);
    std::vector<std::uint32_t> mmpx_scratch_out(wu * kScale4U * hu * kScale4U, 0U);
    std::vector<std::uint32_t> mmpx_scratch(wu * kScale2U * hu * kScale2U, 0U);
    frontend::UpscaleTextureRgba(src, kW, kH, kScale4, no_win, mmpx_owned,
                                 frontend::TextureScaleAlgo::Mmpx);
    frontend::UpscaleTextureRgba(src, kW, kH, kScale4, no_win, mmpx_scratch_out,
                                 frontend::TextureScaleAlgo::Mmpx, mmpx_scratch);
    CHECK(mmpx_owned == mmpx_scratch_out);
}

void TestFaithfulMatchesOff()
{
    constexpr int kOutW = 256;
    constexpr int kOutH = 256;
    frontend::SetDitherMode(static_cast<int>(frontend::DitherMode::Auto));
    frontend::SetOutputFilter(static_cast<int>(frontend::OutputFilter::SharpBilinear));
    const auto img_off = CapturePresentVec(kOutW, kOutH);
    frontend::SetInternalResolution(1U);
    frontend::SetAntiAliasMode(0);
    frontend::SetTextureScale(0);
    frontend::SetTextureScaleAlgo(0);
    frontend::SetTextureFilter(0);
    frontend::SetOutputFilter(0);
    frontend::SetPostFilter(0);
    frontend::SetDitherMode(0);
    frontend::SetColor24Bit(false);
    frontend::SetChromaSmoothing(false);
    frontend::SetPresentLinearFilter(false);
    frontend::SetWidescreenExtraCols(0);
    CHECK(CapturePresentVec(kOutW, kOutH) == img_off);
    frontend::SetAspectMode(static_cast<int>(frontend::AspectMode::FourThree));
}

}

int RunGpuConformanceTest()
{
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "offscreen");
    frontend::RegisterPostFilters();
    frontend::RegisterTextureUpscaler();
    frontend::SetHeadlessMode(true);
    if (!InitPlatform())
    {
        std::fprintf(stderr, "gpu_conformance_test: skipping (no GPU backend available)\n");
        return 0;
    }

    ResetGraph(0);

    TestPolygonCornerSampling();
    TestBof3SpriteAndWindowWrap();
    TestPolygonRoundsUvToNearest();
    TestDitheringRules();
    TestMoveImageOverlapAndSetDrawEnv();
    TestLazyDstNxAllocation();
    TestLoadImageContentHashDedup();
    TestPs1RuleConformanceTable();
    TestPresentAspectModes();
    TestTextureFilterSelectors();
    TestOutputFilterSelectors();
    TestPostFilterChainAndLazyMemory();
    TestWidescreenViewportGeometry();
    TestWidescreenWideTargetAndSnapshot();
    TestTexUpscaleAlgorithm();
    TestTextureScalingCacheAndInvariance();
    TestExtendedTexScaleAlgorithms();
    TestExtendedOutputAndPostMethods();
    TestAaAndCanonicalVramInvariance();
    TestSpriteMsaaNoEdgeBoxArtifact();
    TestTexUpscaleTransparentAndEdgeRules();
    TestForcedDitherSkipsRects();
    TestWidescreenDitherPhaseMatches4x3();
    TestDebandReducesDitherVariance();
    TestFaithfulMatchesOff();
    TestWidescreenReleases43Targets();
    TestMmpxScratchMatchesOwned();
    frontend::ShutdownPlatform();

    if (s_failures != 0)
    {
        std::fprintf(stderr, "gpu_conformance_test: %d failure(s)\n", s_failures);
        return 1;
    }
    return 0;
}
}

int main()
{
    return psx::test::RunGpuConformanceTest();
}
