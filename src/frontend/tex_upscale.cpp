#include "frontend/tex_upscale.h"

#include "frontend/video_sdl3.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <span>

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
    const std::uint32_t g = blend_ch(kByteShiftG);
    const std::uint32_t b = blend_ch(kByteShiftB);
    const std::uint32_t a =
        ((num * 2 >= den) ? (src & kOpaqueAlphaWord) : (dst & kOpaqueAlphaWord));
    if (a == 0U && r < kMinOpaqueChannel && g < kMinOpaqueChannel && b < kMinOpaqueChannel)
    {
        r = kMinOpaqueChannel;
    }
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
    if (n.center == n.right || n.center == n.bottom)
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
    sx = std::clamp(sx, 0, w - 1);
    sy = std::clamp(sy, 0, h - 1);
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
    const std::size_t bx = static_cast<std::size_t>(x) * kScale2x;
    const std::size_t by = static_cast<std::size_t>(y) * kScale2x;
    for (std::size_t ry = 0; ry < static_cast<std::size_t>(kScale2x); ++ry)
    {
        auto* row = dst.data() + ((by + ry) * dst_stride) + bx;
        row[0] = blk.px[ry * kScale2x];
        row[1] = blk.px[(ry * kScale2x) + 1U];
    }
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

} // namespace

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
                        const TexWindowParams& twin, std::span<std::uint32_t> dst) noexcept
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
    for (int y = 0; y < h; ++y)
    {
        for (int x = 0; x < w; ++x)
        {
            if (scale == kScale2x)
            {
                UpscalePixel2x(src, w, h, twin, x, y, dst);
            }
            else
            {
                UpscalePixel4x(src, w, h, twin, x, y, dst);
            }
        }
    }
}

namespace gpu_detail
{
using DecodePsxFn = void (*)(std::span<const std::uint16_t> vram_shadow, int page_x, int page_y,
                             int bpp, std::uint16_t clut, int reg_x, int reg_y, int reg_w,
                             int reg_h, std::span<std::uint32_t> dst);
using UpscaleRgbaFn = void (*)(std::span<const std::uint32_t> src, int w, int h, int scale,
                               const TexWindowParams& twin, std::span<std::uint32_t> dst);
void SetTextureUpscaler(DecodePsxFn decode_fn, UpscaleRgbaFn upscale_fn) noexcept;
}

void RegisterTextureUpscaler() noexcept
{
    gpu_detail::SetTextureUpscaler(&DecodePsxRegionToRgba, &UpscaleTextureRgba);
}

} // namespace frontend
