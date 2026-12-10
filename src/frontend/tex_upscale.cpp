#include "frontend/tex_upscale.h"

#include "core/math.h"
#include "frontend/video_sdl3.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <span>
#include <vector>

namespace frontend
{
namespace
{

constexpr int kVramWidth = 1024;
constexpr int kVramHeight = 512;
constexpr int kVramMaskX = kVramWidth - 1;
constexpr int kVramMaskY = kVramHeight - 1;
constexpr unsigned kMask5 = 0x1FU;
constexpr unsigned kMask4 = 0x0FU;
constexpr unsigned kMask8 = 0xFFU;
constexpr unsigned kShiftG = 5U;
constexpr unsigned kShiftB = 10U;
constexpr unsigned kExpandHi = 3U;
constexpr unsigned kExpandLo = 2U;
constexpr unsigned kByteShiftG = 8U;
constexpr unsigned kByteShiftB = 16U;
constexpr unsigned kByteShiftA = 24U;
constexpr std::uint32_t kOpaqueAlphaWord = 0xFF000000U;
constexpr unsigned kClutMaskX = 63U;
constexpr unsigned kClutMaskY = 511U;
constexpr unsigned kClutShiftY = 6U;
constexpr int kClutUnitX = 16;
constexpr int kClut4Colors = 16;
constexpr int kClut8Colors = 256;
constexpr std::uint16_t kStpMask = 0x8000U;
constexpr std::uint32_t kMinOpaqueChannel = 8U;

constexpr int kTransparentDist = 100000;
constexpr int kStpPenalty = 400;
constexpr int kCornerWeight = 4;
constexpr int kLumaWeight = 2;
constexpr int kChromaWeight = 3;
constexpr int kScale2x = 2;
constexpr int kScale4x = 4;
constexpr std::size_t kBlock2xPixels = 4U;
constexpr std::size_t kBlock4xPixels = 16U;
constexpr int kNumRotations = 4;
constexpr int kRotTr = 3;
constexpr int kBlendQuarterDen = 4;
constexpr int kBlendThreeQuarterNum = 3;
constexpr unsigned kNibbleBits = 4U;
constexpr int kHqxYThresh = 48;
constexpr int kHqxUThresh = 7;
constexpr int kHqxVThresh = 6;
constexpr int kScaleFxThreshold = 90;
constexpr int kBlendEighthDen = 8;
constexpr int kBlendFiveNum = 5;
constexpr int kBlendSevenNum = 7;

std::uint32_t Rgb5551ToRgba32(std::uint16_t v) noexcept
{
    if (v == 0U)
    {
        return 0U;
    }
    const unsigned r5 = v & kMask5;
    const unsigned g5 = (v >> kShiftG) & kMask5;
    const unsigned b5 = (v >> kShiftB) & kMask5;
    const std::uint32_t r8 = (r5 << kExpandHi) | (r5 >> kExpandLo);
    const std::uint32_t g8 = (g5 << kExpandHi) | (g5 >> kExpandLo);
    const std::uint32_t b8 = (b5 << kExpandHi) | (b5 >> kExpandLo);
    const std::uint32_t a8 = (v & kStpMask) != 0U ? kOpaqueAlphaWord : 0U;
    return r8 | (g8 << kByteShiftG) | (b8 << kByteShiftB) | a8;
}

std::uint16_t FetchVramWord(std::span<const std::uint16_t> shadow, int x, int y) noexcept
{
    const int wx = x & kVramMaskX;
    const int wy = y & kVramMaskY;
    return shadow[(static_cast<std::size_t>(wy) * kVramWidth) + static_cast<std::size_t>(wx)];
}

void DecodeClutTable(std::span<const std::uint16_t> shadow, std::uint16_t clut, int count,
                     std::array<std::uint32_t, kClut8Colors>& table) noexcept
{
    const int cx = static_cast<int>(clut & kClutMaskX) * kClutUnitX;
    const int cy = static_cast<int>((clut >> kClutShiftY) & kClutMaskY);
    for (int i = 0; i < count; ++i)
    {
        table[static_cast<std::size_t>(i)] = Rgb5551ToRgba32(FetchVramWord(shadow, cx + i, cy));
    }
}

int ColorDist(std::uint32_t p1, std::uint32_t p2) noexcept
{
    if (p1 == p2)
    {
        return 0;
    }
    if ((p1 == 0U) != (p2 == 0U))
    {
        return kTransparentDist;
    }
    const int r1 = static_cast<int>(p1 & kMask8);
    const int g1 = static_cast<int>((p1 >> kByteShiftG) & kMask8);
    const int b1 = static_cast<int>((p1 >> kByteShiftB) & kMask8);
    const int r2 = static_cast<int>(p2 & kMask8);
    const int g2 = static_cast<int>((p2 >> kByteShiftG) & kMask8);
    const int b2 = static_cast<int>((p2 >> kByteShiftB) & kMask8);
    const int dr = r1 - r2;
    const int dg = g1 - g2;
    const int db = b1 - b2;
    constexpr int kYr = 77;
    constexpr int kYg = 150;
    constexpr int kYb = 29;
    constexpr int kUr = -43;
    constexpr int kUg = -85;
    constexpr int kUb = 128;
    constexpr int kVr = 128;
    constexpr int kVg = -107;
    constexpr int kVb = -21;
    const int dy = (kYr * dr + kYg * dg + kYb * db) >> kByteShiftG;
    const int du = (kUr * dr + kUg * dg + kUb * db) >> kByteShiftG;
    const int dv = (kVr * dr + kVg * dg + kVb * db) >> kByteShiftG;
    int dist = (kLumaWeight * std::abs(dy)) + (kChromaWeight * std::abs(du)) +
               (kChromaWeight * std::abs(dv));
    if ((p1 >> kByteShiftA) != (p2 >> kByteShiftA))
    {
        dist += kStpPenalty;
    }
    return dist;
}

void KeepOpaqueBlackNonZero(std::uint32_t& r, std::uint32_t& g, std::uint32_t& b,
                            std::uint32_t a) noexcept
{
    if (a != 0U || r >= kMinOpaqueChannel || g >= kMinOpaqueChannel || b >= kMinOpaqueChannel)
    {
        return;
    }
    if (g >= r && g >= b)
    {
        g = kMinOpaqueChannel;
    }
    else if (b >= r)
    {
        b = kMinOpaqueChannel;
    }
    else
    {
        r = kMinOpaqueChannel;
    }
}

std::uint32_t BlendPsxPixel(std::uint32_t dst, std::uint32_t src, int num, int den) noexcept
{
    if (dst == src)
    {
        return dst;
    }
    if ((dst == 0U) || (src == 0U))
    {
        return (num * 2 >= den) ? src : dst;
    }
    const int inv = den - num;
    const int half = den / 2;
    const auto blend_ch = [dst, src, num, inv, den, half](unsigned shift) -> std::uint32_t
    {
        const int a = static_cast<int>((dst >> shift) & kMask8);
        const int b = static_cast<int>((src >> shift) & kMask8);
        return static_cast<std::uint32_t>(((a * inv) + (b * num) + half) / den);
    };
    std::uint32_t r = blend_ch(0U);
    std::uint32_t g = blend_ch(kByteShiftG);
    std::uint32_t b = blend_ch(kByteShiftB);
    const std::uint32_t a =
        ((num * 2 >= den) ? (src & kOpaqueAlphaWord) : (dst & kOpaqueAlphaWord));
    KeepOpaqueBlackNonZero(r, g, b, a);
    return r | (g << kByteShiftG) | (b << kByteShiftB) | a;
}

struct CornerNeighbors
{
    std::uint32_t center = 0U;
    std::uint32_t right = 0U;
    std::uint32_t bottom = 0U;
    std::uint32_t diag = 0U;
    std::uint32_t top = 0U;
    std::uint32_t left = 0U;
    std::uint32_t top_right = 0U;
    std::uint32_t bot_left = 0U;
    std::uint32_t right2 = 0U;
    std::uint32_t bot_right2 = 0U;
    std::uint32_t bot2 = 0U;
    std::uint32_t bot2_right = 0U;
};

struct Block2x
{
    std::array<std::uint32_t, kBlock2xPixels> px{};

    std::uint32_t& At(int rot, int r, int c) noexcept
    {
        int rr = r;
        int cc = c;
        if (rot == 1)
        {
            rr = c;
            cc = 1 - r;
        }
        else if (rot == 2)
        {
            rr = 1 - r;
            cc = 1 - c;
        }
        else if (rot == kRotTr)
        {
            rr = 1 - c;
            cc = r;
        }
        return px[(static_cast<std::size_t>(rr) * kScale2x) + static_cast<std::size_t>(cc)];
    }
};

struct Block4x
{
    std::array<std::uint32_t, kBlock4xPixels> px{};

    std::uint32_t& At(int rot, int r, int c) noexcept
    {
        constexpr int kLast = kScale4x - 1;
        int rr = r;
        int cc = c;
        if (rot == 1)
        {
            rr = c;
            cc = kLast - r;
        }
        else if (rot == 2)
        {
            rr = kLast - r;
            cc = kLast - c;
        }
        else if (rot == kRotTr)
        {
            rr = kLast - c;
            cc = r;
        }
        return px[(static_cast<std::size_t>(rr) * kScale4x) + static_cast<std::size_t>(cc)];
    }
};

enum class SlopeKind : std::uint8_t
{
    None,
    Diag45,
    Shallow,
    Steep,
};

SlopeKind ClassifyCorner(const CornerNeighbors& n, std::uint32_t& blend_px) noexcept
{
    if (n.center == n.right || n.center == n.bottom || (n.right == 0U) != (n.bottom == 0U))
    {
        return SlopeKind::None;
    }
    if (n.center == 0U && ColorDist(n.right, n.bottom) >= kScaleFxThreshold)
    {
        return SlopeKind::None;
    }
    const int wd1 = ColorDist(n.center, n.top_right) + ColorDist(n.center, n.bot_left) +
                    ColorDist(n.diag, n.bot2) + ColorDist(n.diag, n.right2) +
                    (kCornerWeight * ColorDist(n.bottom, n.right));
    const int wd2 = ColorDist(n.bottom, n.left) + ColorDist(n.bottom, n.bot2_right) +
                    ColorDist(n.right, n.bot_right2) + ColorDist(n.right, n.top) +
                    (kCornerWeight * ColorDist(n.center, n.diag));
    if (wd1 >= wd2)
    {
        return SlopeKind::None;
    }
    blend_px = ColorDist(n.center, n.right) <= ColorDist(n.center, n.bottom) ? n.right : n.bottom;
    const int fg = ColorDist(n.right, n.bot_left);
    const int hc = ColorDist(n.bottom, n.top_right);
    const bool shallow = (2 * fg <= hc) && (n.center != n.bot_left) && (n.left != n.bot_left);
    const bool steep = (2 * hc <= fg) && (n.center != n.top_right) && (n.top != n.top_right);
    if (shallow && !steep)
    {
        return SlopeKind::Shallow;
    }
    if (steep && !shallow)
    {
        return SlopeKind::Steep;
    }
    return SlopeKind::Diag45;
}

void ApplyCorner2x(Block2x& blk, int rot, const CornerNeighbors& n) noexcept
{
    std::uint32_t blend_px = 0U;
    const SlopeKind kind = ClassifyCorner(n, blend_px);
    if (kind == SlopeKind::None)
    {
        return;
    }
    if (kind == SlopeKind::Shallow)
    {
        blk.At(rot, 1, 1) =
            BlendPsxPixel(blk.At(rot, 1, 1), blend_px, kBlendThreeQuarterNum, kBlendQuarterDen);
        blk.At(rot, 1, 0) = BlendPsxPixel(blk.At(rot, 1, 0), blend_px, 1, kBlendQuarterDen);
    }
    else if (kind == SlopeKind::Steep)
    {
        blk.At(rot, 1, 1) =
            BlendPsxPixel(blk.At(rot, 1, 1), blend_px, kBlendThreeQuarterNum, kBlendQuarterDen);
        blk.At(rot, 0, 1) = BlendPsxPixel(blk.At(rot, 0, 1), blend_px, 1, kBlendQuarterDen);
    }
    else
    {
        blk.At(rot, 1, 1) = BlendPsxPixel(blk.At(rot, 1, 1), blend_px, 1, 2);
    }
}

void ApplyCorner4x(Block4x& blk, int rot, const CornerNeighbors& n) noexcept
{
    std::uint32_t blend_px = 0U;
    const SlopeKind kind = ClassifyCorner(n, blend_px);
    if (kind == SlopeKind::None)
    {
        return;
    }
    constexpr int kR2 = 2;
    constexpr int kR3 = 3;
    if (kind == SlopeKind::Shallow)
    {
        blk.At(rot, kR3, kR3) = BlendPsxPixel(blk.At(rot, kR3, kR3), blend_px, 1, 1);
        blk.At(rot, kR3, kR2) = BlendPsxPixel(blk.At(rot, kR3, kR2), blend_px, 1, 1);
        blk.At(rot, kR2, kR3) =
            BlendPsxPixel(blk.At(rot, kR2, kR3), blend_px, kBlendThreeQuarterNum, kBlendQuarterDen);
        blk.At(rot, kR3, 1) =
            BlendPsxPixel(blk.At(rot, kR3, 1), blend_px, kBlendThreeQuarterNum, kBlendQuarterDen);
        blk.At(rot, kR2, kR2) = BlendPsxPixel(blk.At(rot, kR2, kR2), blend_px, 1, kBlendQuarterDen);
        blk.At(rot, kR3, 0) = BlendPsxPixel(blk.At(rot, kR3, 0), blend_px, 1, kBlendQuarterDen);
    }
    else if (kind == SlopeKind::Steep)
    {
        blk.At(rot, kR3, kR3) = BlendPsxPixel(blk.At(rot, kR3, kR3), blend_px, 1, 1);
        blk.At(rot, kR2, kR3) = BlendPsxPixel(blk.At(rot, kR2, kR3), blend_px, 1, 1);
        blk.At(rot, kR3, kR2) =
            BlendPsxPixel(blk.At(rot, kR3, kR2), blend_px, kBlendThreeQuarterNum, kBlendQuarterDen);
        blk.At(rot, 1, kR3) =
            BlendPsxPixel(blk.At(rot, 1, kR3), blend_px, kBlendThreeQuarterNum, kBlendQuarterDen);
        blk.At(rot, kR2, kR2) = BlendPsxPixel(blk.At(rot, kR2, kR2), blend_px, 1, kBlendQuarterDen);
        blk.At(rot, 0, kR3) = BlendPsxPixel(blk.At(rot, 0, kR3), blend_px, 1, kBlendQuarterDen);
    }
    else
    {
        blk.At(rot, kR3, kR3) = BlendPsxPixel(blk.At(rot, kR3, kR3), blend_px, 1, 1);
        blk.At(rot, kR3, kR2) = BlendPsxPixel(blk.At(rot, kR3, kR2), blend_px, 1, 2);
        blk.At(rot, kR2, kR3) = BlendPsxPixel(blk.At(rot, kR2, kR3), blend_px, 1, 2);
    }
}

struct Patch5x5
{
    std::uint32_t a1 = 0U, b1 = 0U, c1 = 0U;
    std::uint32_t a0 = 0U, a = 0U, b = 0U, c = 0U, c4 = 0U;
    std::uint32_t d0 = 0U, d = 0U, e = 0U, f = 0U, f4 = 0U;
    std::uint32_t g0 = 0U, g = 0U, h = 0U, i = 0U, i4 = 0U;
    std::uint32_t g5 = 0U, h5 = 0U, i5 = 0U;
};

std::uint32_t SampleSrc(std::span<const std::uint32_t> src, int w, int h,
                        const TexWindowParams& twin, int x, int y) noexcept
{
    int sx = x;
    int sy = y;
    if (twin.active)
    {
        const auto gu = static_cast<unsigned>(twin.origin_u + x) & kMask8;
        const auto gv = static_cast<unsigned>(twin.origin_v + y) & kMask8;
        sx = static_cast<int>((gu & twin.mask_x) | twin.off_x) - twin.origin_u;
        sy = static_cast<int>((gv & twin.mask_y) | twin.off_y) - twin.origin_v;
    }
    sx = core::Clamp(sx, 0, w - 1);
    sy = core::Clamp(sy, 0, h - 1);
    return src[(static_cast<std::size_t>(sy) * static_cast<std::size_t>(w)) +
               static_cast<std::size_t>(sx)];
}

Patch5x5 LoadPatch5x5(std::span<const std::uint32_t> src, int w, int h, const TexWindowParams& twin,
                      int x, int y) noexcept
{
    const auto at = [&](int dx, int dy) { return SampleSrc(src, w, h, twin, x + dx, y + dy); };
    Patch5x5 p{};
    p.a1 = at(-1, -2);
    p.b1 = at(0, -2);
    p.c1 = at(1, -2);
    p.a0 = at(-2, -1);
    p.a = at(-1, -1);
    p.b = at(0, -1);
    p.c = at(1, -1);
    p.c4 = at(2, -1);
    p.d0 = at(-2, 0);
    p.d = at(-1, 0);
    p.e = at(0, 0);
    p.f = at(1, 0);
    p.f4 = at(2, 0);
    p.g0 = at(-2, 1);
    p.g = at(-1, 1);
    p.h = at(0, 1);
    p.i = at(1, 1);
    p.i4 = at(2, 1);
    p.g5 = at(-1, 2);
    p.h5 = at(0, 2);
    p.i5 = at(1, 2);
    return p;
}

std::array<CornerNeighbors, kNumRotations> CornersFromPatch(const Patch5x5& p) noexcept
{
    return {{
        {p.e, p.f, p.h, p.i, p.b, p.d, p.c, p.g, p.f4, p.i4, p.h5, p.i5},
        {p.e, p.h, p.d, p.g, p.f, p.b, p.i, p.a, p.h5, p.g5, p.d0, p.g0},
        {p.e, p.d, p.b, p.a, p.h, p.f, p.g, p.c, p.d0, p.a0, p.b1, p.a1},
        {p.e, p.b, p.f, p.c, p.d, p.h, p.a, p.i, p.b1, p.c1, p.f4, p.c4},
    }};
}

void WriteFlatBlock(std::span<std::uint32_t> dst, std::size_t dst_stride, int x, int y, int scale,
                    std::uint32_t color) noexcept
{
    const auto s = static_cast<std::size_t>(scale);
    const std::size_t bx = static_cast<std::size_t>(x) * s;
    const std::size_t by = static_cast<std::size_t>(y) * s;
    for (std::size_t ry = 0; ry < s; ++ry)
    {
        auto* row = dst.data() + ((by + ry) * dst_stride) + bx;
        std::fill_n(row, s, color);
    }
}

void WriteBlock2x(std::span<std::uint32_t> dst, std::size_t dst_stride, int x, int y,
                  const Block2x& blk) noexcept
{
    const std::size_t bx = static_cast<std::size_t>(x) * kScale2x;
    const std::size_t by = static_cast<std::size_t>(y) * kScale2x;
    for (std::size_t ry = 0; ry < static_cast<std::size_t>(kScale2x); ++ry)
    {
        auto* row = dst.data() + ((by + ry) * dst_stride) + bx;
        row[0] = blk.px[ry * kScale2x];
        row[1] = blk.px[(ry * kScale2x) + 1U];
    }
}

void WriteBlock4x(std::span<std::uint32_t> dst, std::size_t dst_stride, int x, int y,
                  const Block4x& blk) noexcept
{
    const std::size_t bx = static_cast<std::size_t>(x) * kScale4x;
    const std::size_t by = static_cast<std::size_t>(y) * kScale4x;
    for (std::size_t ry = 0; ry < static_cast<std::size_t>(kScale4x); ++ry)
    {
        auto* row = dst.data() + ((by + ry) * dst_stride) + bx;
        for (std::size_t rx = 0; rx < static_cast<std::size_t>(kScale4x); ++rx)
        {
            row[rx] = blk.px[(ry * kScale4x) + rx];
        }
    }
}

void UpscalePixel2x(std::span<const std::uint32_t> src, int w, int h, const TexWindowParams& twin,
                    int x, int y, std::span<std::uint32_t> dst) noexcept
{
    const std::uint32_t e = SampleSrc(src, w, h, twin, x, y);
    const std::uint32_t b = SampleSrc(src, w, h, twin, x, y - 1);
    const std::uint32_t d = SampleSrc(src, w, h, twin, x - 1, y);
    const std::uint32_t f = SampleSrc(src, w, h, twin, x + 1, y);
    const std::uint32_t h_px = SampleSrc(src, w, h, twin, x, y + 1);
    const std::size_t dst_stride = static_cast<std::size_t>(w) * kScale2x;
    if (e == b && e == d && e == f && e == h_px)
    {
        WriteFlatBlock(dst, dst_stride, x, y, kScale2x, e);
        return;
    }
    const Patch5x5 patch = LoadPatch5x5(src, w, h, twin, x, y);
    const auto corners = CornersFromPatch(patch);
    Block2x blk{};
    blk.px.fill(e);
    for (int rot = 0; rot < kNumRotations; ++rot)
    {
        ApplyCorner2x(blk, rot, corners[static_cast<std::size_t>(rot)]);
    }
    WriteBlock2x(dst, dst_stride, x, y, blk);
}

void UpscalePixel4x(std::span<const std::uint32_t> src, int w, int h, const TexWindowParams& twin,
                    int x, int y, std::span<std::uint32_t> dst) noexcept
{
    const std::uint32_t e = SampleSrc(src, w, h, twin, x, y);
    const std::uint32_t b = SampleSrc(src, w, h, twin, x, y - 1);
    const std::uint32_t d = SampleSrc(src, w, h, twin, x - 1, y);
    const std::uint32_t f = SampleSrc(src, w, h, twin, x + 1, y);
    const std::uint32_t h_px = SampleSrc(src, w, h, twin, x, y + 1);
    const std::size_t dst_stride = static_cast<std::size_t>(w) * kScale4x;
    if (e == b && e == d && e == f && e == h_px)
    {
        WriteFlatBlock(dst, dst_stride, x, y, kScale4x, e);
        return;
    }
    const Patch5x5 patch = LoadPatch5x5(src, w, h, twin, x, y);
    const auto corners = CornersFromPatch(patch);
    Block4x blk{};
    blk.px.fill(e);
    for (int rot = 0; rot < kNumRotations; ++rot)
    {
        ApplyCorner4x(blk, rot, corners[static_cast<std::size_t>(rot)]);
    }
    WriteBlock4x(dst, dst_stride, x, y, blk);
}

std::uint32_t MmpxLuma(std::uint32_t c) noexcept
{
    if (c == 0U)
    {
        return 0U;
    }
    const std::uint32_t r = c & kMask8;
    const std::uint32_t g = (c >> kByteShiftG) & kMask8;
    const std::uint32_t b = (c >> kByteShiftB) & kMask8;
    return r + g + b + 1U;
}

bool AnyEq3(std::uint32_t v, std::uint32_t a, std::uint32_t b, std::uint32_t c) noexcept
{
    return v == a || v == b || v == c;
}

bool NoneEq4(std::uint32_t v, std::uint32_t a, std::uint32_t b, std::uint32_t c,
             std::uint32_t d) noexcept
{
    return v != a && v != b && v != c && v != d;
}

struct MmpxQuad
{
    std::uint32_t e = 0U;
    std::uint32_t s1 = 0U;
    std::uint32_t s2 = 0U;
    std::uint32_t o1 = 0U;
    std::uint32_t o2 = 0U;
    std::uint32_t d0 = 0U;
    std::uint32_t d1 = 0U;
    std::uint32_t d2 = 0U;
    std::uint32_t p1 = 0U;
    std::uint32_t p2 = 0U;
};

std::uint32_t EvalMmpxCorner(const MmpxQuad& q) noexcept
{
    if (q.s1 != q.s2 || q.s1 == q.o1 || q.s1 == q.o2)
    {
        return q.e;
    }
    const std::uint32_t le = MmpxLuma(q.e);
    const std::uint32_t ls = MmpxLuma(q.s1);
    const bool luma_ok = (le >= ls) || (q.e == q.d0);
    const bool diag_ok = AnyEq3(q.e, q.d0, q.d1, q.d2);
    const bool sharp_ok = (le < ls) || (q.d0 != q.s1) || (q.e != q.p1) || (q.e != q.p2);
    return (luma_ok && diag_ok && sharp_ok) ? q.s1 : q.e;
}

void ApplyMmpxSlopes(const Patch5x5& p, Block2x& blk) noexcept
{
    if (p.e != p.f && p.e == p.c && p.e == p.i && p.e == p.d && p.e == p.d0 && p.f == p.b &&
        p.f == p.h && p.f != p.f4)
    {
        blk.px[1] = p.f;
        blk.px[kRotTr] = p.f;
    }
    if (p.e != p.d && p.e == p.a && p.e == p.g && p.e == p.f && p.e == p.f4 && p.d == p.b &&
        p.d == p.h && p.d != p.d0)
    {
        blk.px[0] = p.d;
        blk.px[2] = p.d;
    }
    if (p.e != p.h && p.e == p.g && p.e == p.i && p.e == p.b && p.e == p.b1 && p.h == p.d &&
        p.h == p.f && p.h != p.h5)
    {
        blk.px[2] = p.h;
        blk.px[kRotTr] = p.h;
    }
    if (p.e != p.b && p.e == p.a && p.e == p.c && p.e == p.h && p.e == p.h5 && p.b == p.d &&
        p.b == p.f && p.b != p.b1)
    {
        blk.px[0] = p.b;
        blk.px[1] = p.b;
    }
}

void ApplyMmpxCrossings(const Patch5x5& p, Block2x& blk) noexcept
{
    if (p.b == p.h || p.d == p.f)
    {
        return;
    }
    if (p.e != p.b && p.e != p.h && p.e != p.d && p.e != p.f)
    {
        return;
    }
    if (p.d == p.b && NoneEq4(p.e, p.d, p.b, p.a, p.c) && p.d == p.g)
    {
        blk.px[0] = p.d;
    }
    if (p.b == p.f && NoneEq4(p.e, p.b, p.f, p.c, p.a) && p.f == p.i)
    {
        blk.px[1] = p.f;
    }
    if (p.d == p.h && NoneEq4(p.e, p.d, p.h, p.g, p.i) && p.d == p.a)
    {
        blk.px[2] = p.d;
    }
    if (p.h == p.f && NoneEq4(p.e, p.h, p.f, p.i, p.g) && p.f == p.c)
    {
        blk.px[kRotTr] = p.f;
    }
}

void UpscaleMmpx2x(std::span<const std::uint32_t> src, int w, int h, const TexWindowParams& twin,
                   std::span<std::uint32_t> dst) noexcept
{
    const std::size_t dst_stride = static_cast<std::size_t>(w) * kScale2x;
    for (int y = 0; y < h; ++y)
    {
        for (int x = 0; x < w; ++x)
        {
            const Patch5x5 p = LoadPatch5x5(src, w, h, twin, x, y);
            if (p.e == p.b && p.e == p.d && p.e == p.f && p.e == p.h && p.e == p.a && p.e == p.c &&
                p.e == p.g && p.e == p.i)
            {
                WriteFlatBlock(dst, dst_stride, x, y, kScale2x, p.e);
                continue;
            }
            Block2x blk{};
            blk.px[0] = EvalMmpxCorner({p.e, p.d, p.b, p.h, p.f, p.a, p.c, p.g, p.b1, p.d0});
            blk.px[1] = EvalMmpxCorner({p.e, p.b, p.f, p.d, p.h, p.c, p.a, p.i, p.b1, p.f4});
            blk.px[2] = EvalMmpxCorner({p.e, p.h, p.d, p.f, p.b, p.g, p.i, p.a, p.d0, p.h5});
            blk.px[kRotTr] = EvalMmpxCorner({p.e, p.f, p.h, p.b, p.d, p.i, p.g, p.c, p.f4, p.h5});
            ApplyMmpxCrossings(p, blk);
            ApplyMmpxSlopes(p, blk);
            WriteBlock2x(dst, dst_stride, x, y, blk);
        }
    }
}

bool HqxDiff(std::uint32_t c1, std::uint32_t c2) noexcept
{
    if (c1 == c2)
    {
        return false;
    }
    if ((c1 == 0U) != (c2 == 0U) || (c1 >> kByteShiftA) != (c2 >> kByteShiftA))
    {
        return true;
    }
    const int dr = static_cast<int>(c1 & kMask8) - static_cast<int>(c2 & kMask8);
    const int dg = static_cast<int>((c1 >> kByteShiftG) & kMask8) -
                   static_cast<int>((c2 >> kByteShiftG) & kMask8);
    const int db = static_cast<int>((c1 >> kByteShiftB) & kMask8) -
                   static_cast<int>((c2 >> kByteShiftB) & kMask8);
    constexpr int kYr = 77;
    constexpr int kYg = 150;
    constexpr int kYb = 29;
    constexpr int kUr = -43;
    constexpr int kUg = -85;
    constexpr int kUb = 128;
    constexpr int kVr = 128;
    constexpr int kVg = -107;
    constexpr int kVb = -21;
    const int dy = std::abs((kYr * dr + kYg * dg + kYb * db) >> kByteShiftG);
    const int du = std::abs((kUr * dr + kUg * dg + kUb * db) >> kByteShiftG);
    const int dv = std::abs((kVr * dr + kVg * dg + kVb * db) >> kByteShiftG);
    return dy > kHqxYThresh || du > kHqxUThresh || dv > kHqxVThresh;
}

std::uint32_t HqxQuadColor(const CornerNeighbors& n, bool& diag_hit, bool& shallow_hit,
                           bool& steep_hit) noexcept
{
    diag_hit = false;
    shallow_hit = false;
    steep_hit = false;
    if (!HqxDiff(n.center, n.right) && !HqxDiff(n.center, n.bottom))
    {
        return n.center;
    }
    if (!HqxDiff(n.right, n.bottom) && HqxDiff(n.center, n.right) && HqxDiff(n.center, n.bottom))
    {
        diag_hit = true;
        const bool ext_r = !HqxDiff(n.right, n.bot_left) && HqxDiff(n.center, n.bot_left);
        const bool ext_b = !HqxDiff(n.bottom, n.top_right) && HqxDiff(n.center, n.top_right);
        shallow_hit = ext_r && !ext_b;
        steep_hit = ext_b && !ext_r;
        return BlendPsxPixel(n.right, n.bottom, 1, 2);
    }
    return n.center;
}

void ApplyHqxCorner2x(Block2x& blk, int rot, const CornerNeighbors& n) noexcept
{
    bool diag_hit = false;
    bool shallow_hit = false;
    bool steep_hit = false;
    const std::uint32_t col = HqxQuadColor(n, diag_hit, shallow_hit, steep_hit);
    if (!diag_hit)
    {
        blk.At(rot, 1, 1) = col;
        return;
    }
    blk.At(rot, 1, 1) = BlendPsxPixel(n.center, col, kBlendThreeQuarterNum, kBlendQuarterDen);
    if (shallow_hit)
    {
        blk.At(rot, 1, 0) = BlendPsxPixel(blk.At(rot, 1, 0), col, 1, kBlendQuarterDen);
    }
    else if (steep_hit)
    {
        blk.At(rot, 0, 1) = BlendPsxPixel(blk.At(rot, 0, 1), col, 1, kBlendQuarterDen);
    }
}

void ApplyHqxCorner4x(Block4x& blk, int rot, const CornerNeighbors& n) noexcept
{
    bool diag_hit = false;
    bool shallow_hit = false;
    bool steep_hit = false;
    const std::uint32_t col = HqxQuadColor(n, diag_hit, shallow_hit, steep_hit);
    constexpr int kR2 = 2;
    constexpr int kR3 = 3;
    if (!diag_hit)
    {
        blk.At(rot, kR3, kR3) = col;
        return;
    }
    blk.At(rot, kR3, kR3) = BlendPsxPixel(n.center, col, kBlendSevenNum, kBlendEighthDen);
    blk.At(rot, kR3, kR2) = BlendPsxPixel(n.center, col, kBlendFiveNum, kBlendEighthDen);
    blk.At(rot, kR2, kR3) = BlendPsxPixel(n.center, col, kBlendFiveNum, kBlendEighthDen);
    blk.At(rot, kR2, kR2) = BlendPsxPixel(n.center, col, 1, kBlendQuarterDen);
    if (shallow_hit)
    {
        blk.At(rot, kR3, 1) = BlendPsxPixel(blk.At(rot, kR3, 1), col, 1, 2);
        blk.At(rot, kR3, 0) = BlendPsxPixel(blk.At(rot, kR3, 0), col, 1, kBlendQuarterDen);
    }
    else if (steep_hit)
    {
        blk.At(rot, 1, kR3) = BlendPsxPixel(blk.At(rot, 1, kR3), col, 1, 2);
        blk.At(rot, 0, kR3) = BlendPsxPixel(blk.At(rot, 0, kR3), col, 1, kBlendQuarterDen);
    }
}

int ScaleFxCornerStrength(const CornerNeighbors& n) noexcept
{
    if (n.center == n.right || n.center == n.bottom || (n.right == 0U) != (n.bottom == 0U))
    {
        return 0;
    }
    const int d_rb = ColorDist(n.right, n.bottom);
    if (n.center == 0U && d_rb >= kScaleFxThreshold)
    {
        return 0;
    }
    const int d_er = ColorDist(n.center, n.right);
    const int d_eb = ColorDist(n.center, n.bottom);
    const int d_ed = ColorDist(n.center, n.diag);
    const int d_rd = ColorDist(n.right, n.diag);
    const int d_bd = ColorDist(n.bottom, n.diag);
    const int ortho_sep = std::min(d_er, d_eb) + std::min(d_rd, d_bd);
    const int diag_cost = (kCornerWeight * d_rb) + d_er + d_eb;
    const int anti_cost = (kCornerWeight * d_ed) + d_rd + d_bd;
    if (ortho_sep < kScaleFxThreshold || diag_cost >= anti_cost)
    {
        return 0;
    }
    return anti_cost - diag_cost;
}

void ApplyScaleFxCorner2x(Block2x& blk, int rot, const CornerNeighbors& n) noexcept
{
    if (ScaleFxCornerStrength(n) <= 0)
    {
        return;
    }
    const std::uint32_t edge = BlendPsxPixel(n.right, n.bottom, 1, 2);
    const bool shallow = ColorDist(n.right, n.bot_left) * 2 < ColorDist(n.bottom, n.top_right) &&
                         ColorDist(n.center, n.bot_left) >= kScaleFxThreshold;
    const bool steep = ColorDist(n.bottom, n.top_right) * 2 < ColorDist(n.right, n.bot_left) &&
                       ColorDist(n.center, n.top_right) >= kScaleFxThreshold;
    blk.At(rot, 1, 1) = BlendPsxPixel(blk.At(rot, 1, 1), edge, kBlendFiveNum, kBlendEighthDen);
    if (shallow && !steep)
    {
        blk.At(rot, 1, 0) = BlendPsxPixel(blk.At(rot, 1, 0), edge, 1, kBlendQuarterDen);
    }
    else if (steep && !shallow)
    {
        blk.At(rot, 0, 1) = BlendPsxPixel(blk.At(rot, 0, 1), edge, 1, kBlendQuarterDen);
    }
}

void ApplyScaleFxCorner4x(Block4x& blk, int rot, const CornerNeighbors& n) noexcept
{
    if (ScaleFxCornerStrength(n) <= 0)
    {
        return;
    }
    constexpr int kR2 = 2;
    constexpr int kR3 = 3;
    const std::uint32_t edge = BlendPsxPixel(n.right, n.bottom, 1, 2);
    const bool shallow = ColorDist(n.right, n.bot_left) * 2 < ColorDist(n.bottom, n.top_right) &&
                         ColorDist(n.center, n.bot_left) >= kScaleFxThreshold;
    const bool steep = ColorDist(n.bottom, n.top_right) * 2 < ColorDist(n.right, n.bot_left) &&
                       ColorDist(n.center, n.top_right) >= kScaleFxThreshold;
    blk.At(rot, kR3, kR3) = BlendPsxPixel(blk.At(rot, kR3, kR3), edge, 1, 1);
    blk.At(rot, kR3, kR2) =
        BlendPsxPixel(blk.At(rot, kR3, kR2), edge, kBlendThreeQuarterNum, kBlendQuarterDen);
    blk.At(rot, kR2, kR3) =
        BlendPsxPixel(blk.At(rot, kR2, kR3), edge, kBlendThreeQuarterNum, kBlendQuarterDen);
    blk.At(rot, kR2, kR2) = BlendPsxPixel(blk.At(rot, kR2, kR2), edge, 1, kBlendQuarterDen);
    if (shallow && !steep)
    {
        blk.At(rot, kR3, 1) =
            BlendPsxPixel(blk.At(rot, kR3, 1), edge, kBlendFiveNum, kBlendEighthDen);
        blk.At(rot, kR3, 0) = BlendPsxPixel(blk.At(rot, kR3, 0), edge, 1, kBlendQuarterDen);
    }
    else if (steep && !shallow)
    {
        blk.At(rot, 1, kR3) =
            BlendPsxPixel(blk.At(rot, 1, kR3), edge, kBlendFiveNum, kBlendEighthDen);
        blk.At(rot, 0, kR3) = BlendPsxPixel(blk.At(rot, 0, kR3), edge, 1, kBlendQuarterDen);
    }
}

void UpscalePatchPixel2x(std::span<const std::uint32_t> src, int w, int h,
                         const TexWindowParams& twin, int x, int y, std::span<std::uint32_t> dst,
                         TextureScaleAlgo algo) noexcept
{
    const Patch5x5 patch = LoadPatch5x5(src, w, h, twin, x, y);
    const std::size_t dst_stride = static_cast<std::size_t>(w) * kScale2x;
    if (patch.e == patch.b && patch.e == patch.d && patch.e == patch.f && patch.e == patch.h)
    {
        WriteFlatBlock(dst, dst_stride, x, y, kScale2x, patch.e);
        return;
    }
    const auto corners = CornersFromPatch(patch);
    Block2x blk{};
    blk.px.fill(patch.e);
    for (int rot = 0; rot < kNumRotations; ++rot)
    {
        const CornerNeighbors& c = corners[static_cast<std::size_t>(rot)];
        if (algo == TextureScaleAlgo::Hqx)
        {
            ApplyHqxCorner2x(blk, rot, c);
        }
        else
        {
            ApplyScaleFxCorner2x(blk, rot, c);
        }
    }
    WriteBlock2x(dst, dst_stride, x, y, blk);
}

void UpscalePatchPixel4x(std::span<const std::uint32_t> src, int w, int h,
                         const TexWindowParams& twin, int x, int y, std::span<std::uint32_t> dst,
                         TextureScaleAlgo algo) noexcept
{
    const Patch5x5 patch = LoadPatch5x5(src, w, h, twin, x, y);
    const std::size_t dst_stride = static_cast<std::size_t>(w) * kScale4x;
    if (patch.e == patch.b && patch.e == patch.d && patch.e == patch.f && patch.e == patch.h)
    {
        WriteFlatBlock(dst, dst_stride, x, y, kScale4x, patch.e);
        return;
    }
    const auto corners = CornersFromPatch(patch);
    Block4x blk{};
    blk.px.fill(patch.e);
    for (int rot = 0; rot < kNumRotations; ++rot)
    {
        const CornerNeighbors& c = corners[static_cast<std::size_t>(rot)];
        if (algo == TextureScaleAlgo::Hqx)
        {
            ApplyHqxCorner4x(blk, rot, c);
        }
        else
        {
            ApplyScaleFxCorner4x(blk, rot, c);
        }
    }
    WriteBlock4x(dst, dst_stride, x, y, blk);
}

void UpscaleMmpx(std::span<const std::uint32_t> src, int w, int h, int scale,
                 const TexWindowParams& twin, std::span<std::uint32_t> dst,
                 std::span<std::uint32_t> scratch) noexcept
{
    if (scale == kScale2x)
    {
        UpscaleMmpx2x(src, w, h, twin, dst);
        return;
    }
    const std::size_t mid_pixels =
        static_cast<std::size_t>(w * kScale2x) * static_cast<std::size_t>(h * kScale2x);
    std::vector<std::uint32_t> owned_mid;
    std::span<std::uint32_t> mid;
    if (scratch.size() >= mid_pixels)
    {
        mid = scratch.subspan(0U, mid_pixels);
    }
    else
    {
        owned_mid.resize(mid_pixels);
        mid = owned_mid;
    }
    UpscaleMmpx2x(src, w, h, twin, mid);
    const TexWindowParams no_twin{};
    UpscaleMmpx2x(mid, w * kScale2x, h * kScale2x, no_twin, dst);
}

void UpscaleRowDispatch(std::span<const std::uint32_t> src, int w, int h, int scale,
                        const TexWindowParams& twin, int y, std::span<std::uint32_t> dst,
                        TextureScaleAlgo algo) noexcept
{
    for (int x = 0; x < w; ++x)
    {
        if (algo == TextureScaleAlgo::Xbrz)
        {
            scale == kScale2x ? UpscalePixel2x(src, w, h, twin, x, y, dst)
                              : UpscalePixel4x(src, w, h, twin, x, y, dst);
        }
        else
        {
            scale == kScale2x ? UpscalePatchPixel2x(src, w, h, twin, x, y, dst, algo)
                              : UpscalePatchPixel4x(src, w, h, twin, x, y, dst, algo);
        }
    }
}

}

void DecodePsxRegionToRgba(std::span<const std::uint16_t> vram_shadow, int page_x, int page_y,
                           int bpp, std::uint16_t clut, int u0, int v0, int w, int h,
                           std::span<std::uint32_t> out_rgba) noexcept
{
    if (vram_shadow.size() < static_cast<std::size_t>(kVramWidth) * kVramHeight || w <= 0 ||
        h <= 0 || out_rgba.size() < static_cast<std::size_t>(w) * static_cast<std::size_t>(h))
    {
        return;
    }
    std::array<std::uint32_t, kClut8Colors> pal{};
    if (bpp == 0)
    {
        DecodeClutTable(vram_shadow, clut, kClut4Colors, pal);
    }
    else if (bpp == 1)
    {
        DecodeClutTable(vram_shadow, clut, kClut8Colors, pal);
    }
    for (int row = 0; row < h; ++row)
    {
        const int vy = page_y + v0 + row;
        auto* dst_row =
            out_rgba.data() + (static_cast<std::size_t>(row) * static_cast<std::size_t>(w));
        for (int col = 0; col < w; ++col)
        {
            const int u = u0 + col;
            if (bpp == 0)
            {
                const std::uint16_t word = FetchVramWord(vram_shadow, page_x + (u >> 2), vy);
                const unsigned idx =
                    (word >> (static_cast<unsigned>(u & 3) * kNibbleBits)) & kMask4;
                dst_row[col] = pal[idx];
            }
            else if (bpp == 1)
            {
                const std::uint16_t word = FetchVramWord(vram_shadow, page_x + (u >> 1), vy);
                const unsigned idx =
                    (word >> (static_cast<unsigned>(u & 1) * kByteShiftG)) & kMask8;
                dst_row[col] = pal[idx];
            }
            else
            {
                dst_row[col] = Rgb5551ToRgba32(FetchVramWord(vram_shadow, page_x + u, vy));
            }
        }
    }
}

void UpscaleTextureRgba(std::span<const std::uint32_t> src, int w, int h, int scale,
                        const TexWindowParams& twin, std::span<std::uint32_t> dst,
                        TextureScaleAlgo algo, std::span<std::uint32_t> scratch) noexcept
{
    if (w <= 0 || h <= 0 || (scale != kScale2x && scale != kScale4x))
    {
        return;
    }
    const auto src_need = static_cast<std::size_t>(w) * static_cast<std::size_t>(h);
    const auto dst_need =
        src_need * static_cast<std::size_t>(scale) * static_cast<std::size_t>(scale);
    if (src.size() < src_need || dst.size() < dst_need)
    {
        return;
    }
    if (algo == TextureScaleAlgo::Mmpx)
    {
        UpscaleMmpx(src, w, h, scale, twin, dst, scratch);
        return;
    }
    for (int y = 0; y < h; ++y)
    {
        UpscaleRowDispatch(src, w, h, scale, twin, y, dst, algo);
    }
}

namespace gpu_detail
{
using DecodePsxFn = void (*)(std::span<const std::uint16_t> vram_shadow, int page_x, int page_y,
                             int bpp, std::uint16_t clut, int reg_x, int reg_y, int reg_w,
                             int reg_h, std::span<std::uint32_t> dst);
using UpscaleRgbaFn = void (*)(std::span<const std::uint32_t> src, int w, int h, int scale,
                               const TexWindowParams& twin, std::span<std::uint32_t> dst,
                               TextureScaleAlgo algo, std::span<std::uint32_t> scratch);
void SetTextureUpscaler(DecodePsxFn decode_fn, UpscaleRgbaFn upscale_fn) noexcept;
}

void RegisterTextureUpscaler() noexcept
{
    gpu_detail::SetTextureUpscaler(&DecodePsxRegionToRgba, &UpscaleTextureRgba);
}

}
