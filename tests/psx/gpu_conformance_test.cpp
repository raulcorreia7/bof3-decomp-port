#include "psx/host_platform.h"
#include "psx/psyq/libgpu.h"
#include "psx/video.h"

#include <SDL3/SDL_hints.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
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
    psx::SetInternalResolution(scale);
    psx::SetDitherMode(0);
    psx::PresentVBlank();
    psx::ResetGpuForSoftReset();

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

bool IsRedRgb555(std::uint16_t px)
{
    constexpr unsigned kShiftG = 5U;
    constexpr unsigned kShiftB = 10U;
    return (px & kChanMask) > 20U && ((px >> kShiftG) & kChanMask) < 4U &&
           ((px >> kShiftB) & kChanMask) < 4U;
}

bool IsGreenRgb555(std::uint16_t px)
{
    constexpr unsigned kShiftG = 5U;
    constexpr unsigned kShiftB = 10U;
    return ((px >> kShiftG) & kChanMask) > 20U && (px & kChanMask) < 4U &&
           ((px >> kShiftB) & kChanMask) < 4U;
}

bool IsBlueRgb555(std::uint16_t px)
{
    constexpr unsigned kShiftG = 5U;
    constexpr unsigned kShiftB = 10U;
    return ((px >> kShiftB) & kChanMask) > 20U && (px & kChanMask) < 4U &&
           ((px >> kShiftG) & kChanMask) < 4U;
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
    unsigned char* rgb = psx::AllocCapturedFrame(cw, ch);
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
    unsigned char* rgb = psx::AllocCapturedFrame(cw, ch);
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

void TestTextureWindowTilingAndOffset()
{
    BeginCanvas(1U);
    std::vector<std::uint16_t> tex(static_cast<std::size_t>(kTexPageSize) *
                                       static_cast<std::size_t>(kTexPageSize),
                                   Rgb5551(31U, 0U, 0U));
    for (int y = 16; y < 24; ++y)
    {
        for (int x = 16; x < 24; ++x)
        {
            tex[GridIdx(x, y, kTexPageSize)] = x < 20 ? Rgb5551(0U, 31U, 0U) : Rgb5551(0U, 0U, 31U);
        }
    }
    UploadTexPage16(tex);

    auto* twin = AllocPrim<DR_TWIN>();
    RECT tw{16, 16, 8, 8};
    SetTexWindow(twin, &tw);
    SubmitPrim(twin);

    const std::uint16_t tpage = GetTPage(2, 0, kTexPageX, kTexPageY);
    EmitFt4(16, 16, 48, 16, 16, 48, 48, 48, 0U, 0U, 32U, 32U, tpage);

    const auto fb = ReadVram(16, 16, 32, 32);
    for (int y = 0; y < 32; ++y)
    {
        for (int x = 0; x < 32; ++x)
        {
            const std::uint16_t px = fb[GridIdx(x, y, 32)];
            CHECK((x & 7) < 4 ? IsGreenRgb555(px) : IsBlueRgb555(px));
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

void DrawSemiQuad(int abr, std::int16_t x0, std::int16_t y0)
{
    auto* dm = AllocPrim<DR_MODE>();
    SetDrawMode(dm, 0, 0, GetTPage(2, abr, 0, 0), nullptr);
    SubmitPrim(dm);

    auto* q = AllocPrim<POLY_F4>();
    SetPolyF4(q);
    SetSemiTrans(q, 1);
    q->r0 = 128U;
    q->g0 = 64U;
    q->b0 = 0U;
    q->x0 = x0;
    q->y0 = y0;
    q->x1 = static_cast<std::int16_t>(x0 + 8);
    q->y1 = y0;
    q->x2 = x0;
    q->y2 = static_cast<std::int16_t>(y0 + 8);
    q->x3 = static_cast<std::int16_t>(x0 + 8);
    q->y3 = static_cast<std::int16_t>(y0 + 8);
    SubmitPrim(q);
}

void TestSemiTransparencyModes()
{
    BeginCanvas(1U);
    EmitTile(0, 0, 64, 64, 128U, 128U, 128U);
    for (int abr = 0; abr < 4; ++abr)
    {
        DrawSemiQuad(abr, static_cast<std::int16_t>(abr * 16), 0);
    }
    const auto row = ReadVram(0, 4, 64, 1);
    const auto chan = [](std::uint16_t px, unsigned shift) -> int
    { return static_cast<int>((px >> shift) & kChanMask); };

    CHECK(std::abs(chan(row[4], 0U) - 16) <= 1 && std::abs(chan(row[4], 5U) - 12) <= 1 &&
          std::abs(chan(row[4], 10U) - 8) <= 1);
    CHECK(chan(row[20], 0U) == 31 && std::abs(chan(row[20], 5U) - 24) <= 1 &&
          std::abs(chan(row[20], 10U) - 16) <= 1);
    CHECK(chan(row[36], 0U) <= 1 && std::abs(chan(row[36], 5U) - 8) <= 1 &&
          std::abs(chan(row[36], 10U) - 16) <= 1);
    CHECK(std::abs(chan(row[52], 0U) - 20) <= 1 && std::abs(chan(row[52], 5U) - 18) <= 1 &&
          std::abs(chan(row[52], 10U) - 16) <= 1);
}

void TestMaskBitControl()
{
    constexpr std::uint32_t kGp0MaskSet = 0xE6000001U;
    constexpr std::uint32_t kGp0MaskCheck = 0xE6000002U;
    constexpr std::uint32_t kGp0MaskOff = 0xE6000000U;

    SubmitRawGp0(kGp0MaskSet);
    EmitTile(0, 32, 8, 8, 248U, 0U, 0U);
    SubmitRawGp0(kGp0MaskCheck);
    EmitTile(0, 32, 16, 8, 0U, 248U, 0U);
    SubmitRawGp0(kGp0MaskOff);

    const auto masked = ReadVram(0, 36, 16, 1);
    CHECK((masked[4] & kStpBit) != 0U && IsRedRgb555(masked[4]));
    CHECK(IsGreenRgb555(masked[12]));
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

}
}

int main()
{
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "offscreen");
    psx::SetHeadlessMode(true);
    if (!InitPlatform())
    {
        std::fprintf(stderr, "gpu_conformance_test: skipping (no GPU backend available)\n");
        return 0;
    }

    ResetGraph(0);

    psx::test::TestPolygonCornerSampling();
    psx::test::TestBof3SpriteAndWindowWrap();
    psx::test::TestPolygonRoundsUvToNearest();
    psx::test::TestTextureWindowTilingAndOffset();
    psx::test::TestSemiTransparencyModes();
    psx::test::TestMaskBitControl();
    psx::test::TestDitheringRules();
    psx::test::TestMoveImageOverlapAndSetDrawEnv();
    psx::ShutdownPlatform();

    if (psx::test::s_failures != 0)
    {
        std::fprintf(stderr, "gpu_conformance_test: %d failure(s)\n", psx::test::s_failures);
        return 1;
    }
    return 0;
}
