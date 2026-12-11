#include "game/emi.h"

#include "psx/address_space.h"
#include "psx/audio.h"
#include "psx/disc.h"

#include "core/bits.h"
#include "core/endian.h"
#include "core/hash.h"
#include "core/log.h"
#include "core/math.h"
#include "core/memory.h"
#include "machine/images.h"
#include "machine/overlay_registry.h"
#include "machine/ui_skin.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace
{
constexpr std::uint32_t kEmiSectorBytes = 0x800U;
constexpr std::uint32_t kEmiSectorRoundMask = 0x7FFU;
constexpr std::size_t kEmiTagOffset = 8U;
constexpr std::size_t kEmiTocEntryBytes = 16U;
constexpr std::size_t kEmiOffLoadArg = 4U;
constexpr std::size_t kEmiOffFirstWord = 8U;
constexpr std::size_t kEmiOffType = 12U;
constexpr std::uint16_t kEmiTypeRam = 0U;
constexpr std::uint16_t kEmiTypeVram = 3U;
constexpr std::uint16_t kEmiTypeVabHeader = 6U;
constexpr std::uint16_t kEmiTypeVabBody = 7U;
constexpr std::uint16_t kEmiTypeSeTable = 8U;
constexpr std::uint32_t kSndBankCommonLoadArg = 1U;
constexpr std::string_view kEmiTag = "MATH_TBL";
constexpr std::string_view kFirstEmiPath = "BIN/ETC/FIRST.EMI";
constexpr std::string_view kStartEmiPath = "BIN/ETC/START.EMI";

constexpr std::uint32_t kFontTpageLoadArg = 0x1E000200U;
constexpr std::uint32_t kFrameTpageLoadArg = 0x1C080200U;
constexpr std::uint32_t kWindowTpageLoadArg = 0x1A080200U;
constexpr std::uint32_t kClutRow480LoadArg = 0x80033800U;
constexpr std::uint32_t kClutRow481LoadArg = 0x80033A00U;
constexpr std::uint32_t kClutRowBytes = 512U;
constexpr std::size_t kClutColorsPerRow = 256U;
constexpr std::size_t kClutPaletteStride = 16U;
constexpr std::size_t kVramTileDim = 32U;
constexpr std::size_t kRgbaBytes = 4U;
constexpr int kSkinAtlasW = 512;
constexpr int kSkinAtlasH = 256;

struct VramPage4bpp
{
    int width_px = 0;
    int height_px = 0;
    std::vector<std::uint8_t> bytes;
};

struct RgbaColor
{
    std::uint8_t r = 0U;
    std::uint8_t g = 0U;
    std::uint8_t b = 0U;
    std::uint8_t a = 0U;
};

RgbaColor DecodePs1Color(std::uint16_t c) noexcept
{
    if (c == 0U)
    {
        return {};
    }
    constexpr std::uint16_t kMask5 = 0x1FU;
    constexpr unsigned kShiftG = 5U;
    constexpr unsigned kShiftB = 10U;
    constexpr unsigned kShiftUp = 3U;
    constexpr unsigned kShiftDown = 2U;
    constexpr std::uint8_t kOpaque = 255U;
    const auto expand = [](std::uint16_t v) noexcept -> std::uint8_t
    { return static_cast<std::uint8_t>((v << kShiftUp) | (v >> kShiftDown)); };
    return {
        expand(c & kMask5),
        expand((c >> kShiftG) & kMask5),
        expand((c >> kShiftB) & kMask5),
        kOpaque,
    };
}

std::uint32_t PackRgba(RgbaColor c) noexcept
{
    constexpr unsigned kShiftG = 8U;
    constexpr unsigned kShiftB = 16U;
    constexpr unsigned kShiftA = 24U;
    return static_cast<std::uint32_t>(c.r) | (static_cast<std::uint32_t>(c.g) << kShiftG) |
           (static_cast<std::uint32_t>(c.b) << kShiftB) |
           (static_cast<std::uint32_t>(c.a) << kShiftA);
}

bool UnpackVramEntry(std::span<const std::uint8_t> archive, const bof3::EmiTocEntry& entry,
                     VramPage4bpp& out)
{
    constexpr unsigned kColsShift = 8U;
    constexpr std::uint32_t kColsMask = 0x3FU;
    const auto cols = static_cast<std::size_t>((entry.load_arg >> kColsShift) & kColsMask);
    const std::size_t sectors = (static_cast<std::size_t>(entry.size) + kEmiSectorRoundMask) /
                                static_cast<std::size_t>(kEmiSectorBytes);
    if (cols == 0U || sectors == 0U || (sectors % cols) != 0U)
    {
        return false;
    }
    const std::size_t rows = sectors / cols;
    const std::size_t row_bytes = cols * kVramTileDim * 2U;
    out.width_px = static_cast<int>(row_bytes * 2U);
    out.height_px = static_cast<int>(rows * kVramTileDim);
    out.bytes.assign(row_bytes * static_cast<std::size_t>(out.height_px), 0U);
    constexpr std::size_t kTileRowBytes = kVramTileDim * 2U;
    for (std::size_t s = 0U; s < sectors; ++s)
    {
        const std::size_t src_off =
            static_cast<std::size_t>(entry.data_offset) + (s * kEmiSectorBytes);
        if (src_off + kEmiSectorBytes > archive.size())
        {
            return false;
        }
        const std::size_t tile_col = s % cols;
        const std::size_t tile_row = s / cols;
        for (std::size_t y = 0U; y < kVramTileDim; ++y)
        {
            const std::size_t dst_off =
                (((tile_row * kVramTileDim) + y) * row_bytes) + (tile_col * kTileRowBytes);
            core::MemoryCopy(out.bytes.data() + dst_off,
                             archive.data() + src_off + (y * kTileRowBytes), kTileRowBytes);
        }
    }
    return true;
}

bool ReadClutRow(std::span<const std::uint8_t> archive, const bof3::EmiTocEntry& entry,
                 std::array<std::uint16_t, kClutColorsPerRow>& out)
{
    if (entry.size < kClutRowBytes ||
        static_cast<std::size_t>(entry.data_offset) + kClutRowBytes > archive.size())
    {
        return false;
    }
    const std::uint8_t* p = archive.data() + entry.data_offset;
    for (std::size_t i = 0U; i < kClutColorsPerRow; ++i)
    {
        out[i] = core::ReadLe16(p + (i * 2U));
    }
    return true;
}

void Blit4bppRegion(const VramPage4bpp& page, int src_x, int src_y, int w, int h,
                    const std::array<std::uint16_t, kClutColorsPerRow>& clut_row, int palette_idx,
                    std::vector<std::uint8_t>& atlas, int dst_x, int dst_y)
{
    constexpr std::uint8_t kNibbleMask = 0x0FU;
    constexpr unsigned kNibbleShift = 4U;
    constexpr std::size_t kAlphaOff = 3U;
    const std::size_t page_stride = static_cast<std::size_t>(page.width_px) / 2U;
    const std::size_t pal_base = static_cast<std::size_t>(palette_idx) * kClutPaletteStride;
    for (int y = 0; y < h; ++y)
    {
        const int py = src_y + y;
        if (py < 0 || py >= page.height_px)
        {
            continue;
        }
        for (int x = 0; x < w; ++x)
        {
            const int px = src_x + x;
            if (px < 0 || px >= page.width_px)
            {
                continue;
            }
            const std::uint8_t byte = page.bytes[(static_cast<std::size_t>(py) * page_stride) +
                                                 (static_cast<std::size_t>(px) / 2U)];
            const auto idx = static_cast<std::uint8_t>(
                (byte >> ((static_cast<unsigned>(px) & 1U) * kNibbleShift)) & kNibbleMask);
            const RgbaColor col = DecodePs1Color(clut_row[pal_base + idx]);
            const std::size_t off =
                ((static_cast<std::size_t>(dst_y + y) * static_cast<std::size_t>(kSkinAtlasW)) +
                 static_cast<std::size_t>(dst_x + x)) *
                kRgbaBytes;
            atlas[off + 0U] = col.r;
            atlas[off + 1U] = col.g;
            atlas[off + 2U] = col.b;
            atlas[off + kAlphaOff] = col.a;
        }
    }
}

void CopyAtlasPixel(std::vector<std::uint8_t>& atlas, int sx, int sy, int dx, int dy)
{
    const std::size_t src =
        ((static_cast<std::size_t>(sy) * static_cast<std::size_t>(kSkinAtlasW)) +
         static_cast<std::size_t>(sx)) *
        kRgbaBytes;
    const std::size_t dst =
        ((static_cast<std::size_t>(dy) * static_cast<std::size_t>(kSkinAtlasW)) +
         static_cast<std::size_t>(dx)) *
        kRgbaBytes;
    core::MemoryCopy(atlas.data() + dst, atlas.data() + src, kRgbaBytes);
}

void ExtrudeBorder1px(std::vector<std::uint8_t>& atlas, int x, int y, int w, int h)
{
    for (int i = 0; i < w; ++i)
    {
        CopyAtlasPixel(atlas, x + i, y, x + i, y - 1);
        CopyAtlasPixel(atlas, x + i, y + h - 1, x + i, y + h);
    }
    for (int j = -1; j <= h; ++j)
    {
        CopyAtlasPixel(atlas, x, y + j, x - 1, y + j);
        CopyAtlasPixel(atlas, x + w - 1, y + j, x + w, y + j);
    }
}

machine::SkinUvRect MakeUvRect(int x, int y, int w, int h) noexcept
{
    const float inv_w = 1.0F / static_cast<float>(kSkinAtlasW);
    const float inv_h = 1.0F / static_cast<float>(kSkinAtlasH);
    return {
        .u0 = static_cast<float>(x) * inv_w,
        .v0 = static_cast<float>(y) * inv_h,
        .u1 = static_cast<float>(x + w) * inv_w,
        .v1 = static_cast<float>(y + h) * inv_h,
        .width = w,
        .height = h,
    };
}

void BakeOrnateNineSlice(const VramPage4bpp& frame_page,
                         const std::array<std::uint16_t, kClutColorsPerRow>& clut481,
                         machine::BakedUiSkin& out)
{
    constexpr int kFramePal = 11;
    constexpr int kSrcX = 0;
    constexpr int kSrcY = 192;
    constexpr int kFrameW = 24;
    constexpr int kFrameH = 21;
    constexpr int kCorner = 6;
    constexpr int kDstX = 3;
    constexpr int kDstY = 3;
    Blit4bppRegion(frame_page, kSrcX, kSrcY, kFrameW, kFrameH, clut481, kFramePal, out.rgba, kDstX,
                   kDstY);
    ExtrudeBorder1px(out.rgba, kDstX, kDstY, kFrameW, kFrameH);
    const float inv_w = 1.0F / static_cast<float>(kSkinAtlasW);
    const float inv_h = 1.0F / static_cast<float>(kSkinAtlasH);
    out.frame = machine::SkinNineSlice{
        .u0 = static_cast<float>(kDstX) * inv_w,
        .v0 = static_cast<float>(kDstY) * inv_h,
        .u1 = static_cast<float>(kDstX + kFrameW) * inv_w,
        .v1 = static_cast<float>(kDstY + kFrameH) * inv_h,
        .inner_u0 = static_cast<float>(kDstX + kCorner) * inv_w,
        .inner_v0 = static_cast<float>(kDstY + kCorner) * inv_h,
        .inner_u1 = static_cast<float>(kDstX + kFrameW - kCorner) * inv_w,
        .inner_v1 = static_cast<float>(kDstY + kFrameH - kCorner) * inv_h,
        .border_l = static_cast<float>(kCorner),
        .border_t = static_cast<float>(kCorner),
        .border_r = static_cast<float>(kCorner),
        .border_b = static_cast<float>(kCorner),
    };
}

void BakeWindowFramePieces(const VramPage4bpp& win_page,
                           const std::array<std::uint16_t, kClutColorsPerRow>& clut481,
                           machine::BakedUiSkin& out)
{
    constexpr int kFramePal = 11;
    constexpr int kCornerDim = 16;
    constexpr int kEdgeDim = 8;
    constexpr int kDstY = 30;

    struct PieceSpec
    {
        int sx;
        int sy;
        int w;
        int h;
        int dx;
        machine::SkinUvRect* target;
    };

    const std::array<PieceSpec, 10> pieces = {{
        {96, 152, kCornerDim, kCornerDim, 4, &out.window_frame.tl},
        {120, 152, kCornerDim, kCornerDim, 24, &out.window_frame.tr},
        {136, 152, kCornerDim, kCornerDim, 44, &out.window_frame.bl},
        {160, 152, kCornerDim, kCornerDim, 64, &out.window_frame.br},
        {112, 152, kEdgeDim, kEdgeDim, 86, &out.window_frame.t},
        {152, 160, kEdgeDim, kEdgeDim, 98, &out.window_frame.b},
        {176, 152, kEdgeDim, kEdgeDim, 110, &out.window_frame.l},
        {176, 160, kEdgeDim, kEdgeDim, 122, &out.window_frame.r},
        {112, 160, kEdgeDim, kEdgeDim, 134, &out.window_frame.fill},
        {88, 152, kEdgeDim, kEdgeDim, 146, &out.scrollbar_thumb},
    }};
    for (const PieceSpec& p : pieces)
    {
        Blit4bppRegion(win_page, p.sx, p.sy, p.w, p.h, clut481, kFramePal, out.rgba, p.dx, kDstY);
        ExtrudeBorder1px(out.rgba, p.dx, kDstY, p.w, p.h);
        *p.target = MakeUvRect(p.dx, kDstY, p.w, p.h);
    }
}

int MapAsciiToGame8x12Code(char ch) noexcept
{
    if ((ch >= '0' && ch <= '9') || (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z'))
    {
        return static_cast<unsigned char>(ch);
    }

    struct PunctMap
    {
        char ch;
        int code;
    };

    static constexpr std::array<PunctMap, 18> kPunct = {{
        {'(', 0x3A},
        {')', 0x3B},
        {',', 0x3C},
        {'-', 0x3D},
        {'.', 0x3E},
        {'/', 0x3F},
        {'=', 0x40},
        {'<', 0x7D},
        {'>', 0x85},
        {'?', 0x5C},
        {'!', 0x5D},
        {'+', 0x8B},
        {'&', 0x8D},
        {'\'', 0x8E},
        {':', 0x8F},
        {'"', 0x90},
        {';', 0x91},
        {'%', 0x93},
    }};
    for (const PunctMap& p : kPunct)
    {
        if (p.ch == ch)
        {
            return p.code;
        }
    }
    return -1;
}

bool FindGlyphInkBounds(const std::vector<std::uint8_t>& atlas, int dx, int dy, int w, int h,
                        int& min_x, int& max_x) noexcept
{
    constexpr std::size_t kAlphaOff = 3U;
    min_x = w;
    max_x = -1;
    for (int y = 0; y < h; ++y)
    {
        for (int x = 0; x < w; ++x)
        {
            const std::size_t off =
                ((static_cast<std::size_t>(dy + y) * static_cast<std::size_t>(kSkinAtlasW)) +
                 static_cast<std::size_t>(dx + x)) *
                kRgbaBytes;
            if (atlas[off + kAlphaOff] != 0U)
            {
                min_x = std::min(min_x, x);
                max_x = std::max(max_x, x);
            }
        }
    }
    return max_x >= min_x;
}

machine::SkinGlyph MeasureBakedGlyph(const std::vector<std::uint8_t>& atlas, int dx, int dy, int w,
                                     int h, char ch) noexcept
{
    constexpr std::uint8_t kSpaceAdv = 4U;
    constexpr std::uint8_t kDigitAdv = 8U;
    constexpr std::uint8_t kMinAdv = 3U;
    constexpr std::uint8_t kPunctMinAdv = 4U;
    constexpr std::uint8_t kMaxAdv = 8U;
    machine::SkinGlyph g{};
    g.uv = MakeUvRect(dx, dy, w, h);
    int min_x = 0;
    int max_x = -1;
    if (ch == ' ' || !FindGlyphInkBounds(atlas, dx, dy, w, h, min_x, max_x))
    {
        g.advance = kSpaceAdv;
        return g;
    }
    const int ink_w = max_x - min_x + 1;
    const bool narrow = ch == ':' || ch == '.' || ch == ',' || ch == ';' || ch == '!';
    g.bearing_x = static_cast<std::int8_t>(narrow ? std::max(0, min_x - 1) : min_x);
    g.ink_w = static_cast<std::uint8_t>(ink_w);
    if (ch >= '0' && ch <= '9')
    {
        g.advance = kDigitAdv;
    }
    else
    {
        const int min_adv = static_cast<int>(narrow ? kPunctMinAdv : kMinAdv);
        const int pad = narrow ? 2 : 1;
        g.advance =
            static_cast<std::uint8_t>(core::Clamp(ink_w + pad, min_adv, static_cast<int>(kMaxAdv)));
    }
    return g;
}

void BakePsButtonsAndSymbols(const VramPage4bpp& font_page,
                             const std::array<std::uint16_t, kClutColorsPerRow>& clut480,
                             machine::BakedUiSkin& out)
{
    constexpr int kMsgCols = 31;
    constexpr int kGlyphW = 8;
    constexpr int kGlyphH = 12;
    constexpr int kMsgBaseY = 72;
    constexpr int kPsFirstCode = 0x80;
    constexpr int kPsDstX = 192;
    constexpr int kPsDstY = 4;
    constexpr int kPsStepX = 12;
    constexpr std::array<int, machine::kSkinPsButtonCount> kPsPals = {2, 1, 6, 5};
    for (std::size_t i = 0U; i < machine::kSkinPsButtonCount; ++i)
    {
        const int rel = (kPsFirstCode + static_cast<int>(i)) - static_cast<int>('0');
        const int dx = kPsDstX + (static_cast<int>(i) * kPsStepX);
        Blit4bppRegion(font_page, (rel % kMsgCols) * kGlyphW,
                       ((rel / kMsgCols) * kGlyphH) + kMsgBaseY, kGlyphW, kGlyphH, clut480,
                       kPsPals[i], out.rgba, dx, kPsDstY);
        out.ps_buttons[i] = MakeUvRect(dx, kPsDstY, kGlyphW, kGlyphH);
    }
    constexpr int kSymDstX = 248;
    constexpr std::array<int, machine::kSkinSymbolCount> kSymCodes = {0x7B, 0x7C, 0x7D, 0x7E,
                                                                      0x84, 0x85, 0x5E, 0x5F};
    for (std::size_t i = 0U; i < machine::kSkinSymbolCount; ++i)
    {
        const int rel = kSymCodes[i] - static_cast<int>('0');
        const int dx = kSymDstX + (static_cast<int>(i) * kPsStepX);
        Blit4bppRegion(font_page, (rel % kMsgCols) * kGlyphW,
                       ((rel / kMsgCols) * kGlyphH) + kMsgBaseY, kGlyphW, kGlyphH, clut480, 0,
                       out.rgba, dx, kPsDstY);
        out.font_symbols[i] = MakeUvRect(dx, kPsDstY, kGlyphW, kGlyphH);
    }
}

void BakeFontGlyphs(const VramPage4bpp& font_page,
                    const std::array<std::uint16_t, kClutColorsPerRow>& clut480,
                    machine::BakedUiSkin& out)
{
    BakePsButtonsAndSymbols(font_page, clut480, out);
    constexpr int kMsgCols = 31;
    constexpr int kGlyphW = 8;
    constexpr int kGlyphH = 12;
    constexpr int kMsgBaseY = 72;
    constexpr int kAsciiDstY = 64;
    constexpr int kAsciiStepX = 10;
    constexpr int kAsciiStepY = 14;
    constexpr int kAsciiCols = 32;
    constexpr int kSmallGlyphDim = 8;
    constexpr int kSmallPadY = 2;
    constexpr int kSmallCols = 32;
    for (std::size_t slot = 0U; slot < machine::kSkinAsciiCount; ++slot)
    {
        const char ch = static_cast<char>(machine::kSkinAsciiStart + slot);
        const int dx = 4 + (static_cast<int>(slot % kAsciiCols) * kAsciiStepX);
        const int dy = kAsciiDstY + (static_cast<int>(slot / kAsciiCols) * kAsciiStepY);
        const int code = MapAsciiToGame8x12Code(ch);
        if (code >= 0)
        {
            const int rel = code - static_cast<int>('0');
            Blit4bppRegion(font_page, (rel % kMsgCols) * kGlyphW,
                           ((rel / kMsgCols) * kGlyphH) + kMsgBaseY, kGlyphW, kGlyphH, clut480, 0,
                           out.rgba, dx, dy);
        }
        else if (ch != ' ')
        {
            const auto idx8 = static_cast<int>(slot);
            Blit4bppRegion(font_page, (idx8 % kSmallCols) * kSmallGlyphDim,
                           (idx8 / kSmallCols) * kSmallGlyphDim, kSmallGlyphDim, kSmallGlyphDim,
                           clut480, 0, out.rgba, dx, dy + kSmallPadY);
        }
        out.font_ascii[slot] = MeasureBakedGlyph(out.rgba, dx, dy, kGlyphW, kGlyphH, ch);
    }
}

void BakeIcons8(const VramPage4bpp& font_page,
                const std::array<std::uint16_t, kClutColorsPerRow>& clut480,
                machine::BakedUiSkin& out)
{
    constexpr int kIcon8Dim = 8;
    constexpr int kIcon8SrcBaseX = 56;
    constexpr int kIcon8SrcY = 248;
    constexpr int kIcon8DstY = 128;
    constexpr int kIcon8StepX = 10;
    constexpr int kIcon8PalDefault = 12;
    constexpr int kIcon8PalAlt = 14;
    constexpr int kAltIconA = 1;
    constexpr int kAltIconB = 3;
    constexpr int kAltIconC = 15;
    for (std::size_t i = 0U; i < machine::kSkinIcon8Count; ++i)
    {
        const auto id = static_cast<int>(i);
        const int pal = (id == kAltIconA || id == kAltIconB || id == kAltIconC) ? kIcon8PalAlt
                                                                                : kIcon8PalDefault;
        const int dx = 4 + (id * kIcon8StepX);
        Blit4bppRegion(font_page, kIcon8SrcBaseX + (id * kIcon8Dim), kIcon8SrcY, kIcon8Dim,
                       kIcon8Dim, clut480, pal, out.rgba, dx, kIcon8DstY);
        out.icons8[i] = MakeUvRect(dx, kIcon8DstY, kIcon8Dim, kIcon8Dim);
    }
}

void BakeSingleIcon16(const VramPage4bpp& font_page, const VramPage4bpp& frame_page,
                      const std::array<std::uint16_t, kClutColorsPerRow>& clut480, int slot,
                      int pal, machine::BakedUiSkin& out)
{
    constexpr int kIcon16Dim = 16;
    constexpr int kIcon16DstY = 144;
    constexpr int kIcon16StepX = 18;
    constexpr int kFontIcon16Count = 12;
    constexpr int kFrameIcon16End = 20;
    constexpr int kFontIcon16SrcX = 56;
    constexpr int kFontIcon16SrcY = 232;
    constexpr int kFrameIcon16SrcX = 120;
    constexpr int kFrameIcon16SrcY = 208;
    constexpr int kLastIcon16SrcX = 168;
    constexpr int kLastIcon16SrcY = 240;
    constexpr int kLastIcon16Dim = 15;
    const int dx = 4 + (slot * kIcon16StepX);
    if (slot < kFontIcon16Count)
    {
        Blit4bppRegion(font_page, kFontIcon16SrcX + (slot * kIcon16Dim), kFontIcon16SrcY,
                       kIcon16Dim, kIcon16Dim, clut480, pal, out.rgba, dx, kIcon16DstY);
        out.icons16[static_cast<std::size_t>(slot)] =
            MakeUvRect(dx, kIcon16DstY, kIcon16Dim, kIcon16Dim);
        return;
    }
    if (slot < kFrameIcon16End)
    {
        Blit4bppRegion(frame_page, kFrameIcon16SrcX + ((slot - kFontIcon16Count) * kIcon16Dim),
                       kFrameIcon16SrcY, kIcon16Dim, kIcon16Dim, clut480, pal, out.rgba, dx,
                       kIcon16DstY);
        out.icons16[static_cast<std::size_t>(slot)] =
            MakeUvRect(dx, kIcon16DstY, kIcon16Dim, kIcon16Dim);
        return;
    }
    Blit4bppRegion(frame_page, kLastIcon16SrcX, kLastIcon16SrcY, kLastIcon16Dim, kLastIcon16Dim,
                   clut480, pal, out.rgba, dx, kIcon16DstY);
    out.icons16[static_cast<std::size_t>(slot)] =
        MakeUvRect(dx, kIcon16DstY, kLastIcon16Dim, kLastIcon16Dim);
}

void BakeIcons(const VramPage4bpp& font_page, const VramPage4bpp& frame_page,
               const std::array<std::uint16_t, kClutColorsPerRow>& clut480,
               machine::BakedUiSkin& out)
{
    BakeIcons8(font_page, clut480, out);
    constexpr std::array<int, machine::kSkinIcon16Count> kIcon16Pals = {
        8, 9, 8, 9, 8, 8, 8, 8, 8, 9, 9, 9, 8, 8, 9, 9, 8, 9, 9, 9, 9};
    for (std::size_t i = 0U; i < machine::kSkinIcon16Count; ++i)
    {
        BakeSingleIcon16(font_page, frame_page, clut480, static_cast<int>(i), kIcon16Pals[i], out);
    }
}

void BoostPixelRgb(std::uint8_t* px) noexcept
{
    constexpr std::size_t kRgbChannels = 3U;
    constexpr std::size_t kAlphaOff = 3U;
    constexpr int kAltBoostNum = 9;
    constexpr int kAltBoostDen = 8;
    constexpr int kAltBrightMin = 40;
    constexpr int kMaxByte = 255;
    if (px[kAlphaOff] == 0U)
    {
        return;
    }
    for (std::size_t ch = 0U; ch < kRgbChannels; ++ch)
    {
        const int v = static_cast<int>(px[ch]);
        if (v >= kAltBrightMin)
        {
            px[ch] =
                static_cast<std::uint8_t>(std::min(kMaxByte, (v * kAltBoostNum) / kAltBoostDen));
        }
    }
}

void BoostAtlasRegion(std::vector<std::uint8_t>& rgba, int dst_x, int dst_y, int w, int h) noexcept
{
    for (int y = 0; y < h; ++y)
    {
        for (int x = 0; x < w; ++x)
        {
            const std::size_t off =
                ((static_cast<std::size_t>(dst_y + y) * static_cast<std::size_t>(kSkinAtlasW)) +
                 static_cast<std::size_t>(dst_x + x)) *
                kRgbaBytes;
            BoostPixelRgb(rgba.data() + off);
        }
    }
}

void BakeFontAndSprites(const VramPage4bpp& font_page, const VramPage4bpp& frame_page,
                        const std::array<std::uint16_t, kClutColorsPerRow>& clut480,
                        const std::array<std::uint16_t, kClutColorsPerRow>& clut481,
                        machine::BakedUiSkin& out)
{
    constexpr int kTileSrcY = 240;
    constexpr int kTileDim = 16;
    constexpr int kTileDstX = 49;
    constexpr int kTileDstY = 3;
    constexpr int kTileStepX = 20;
    constexpr std::size_t kBorderOffsetBase = 4U;
    constexpr std::size_t kBorderStyleStride = 32U;
    constexpr std::size_t kBorderSemiOffset = 16U;
    for (std::size_t st = 0U; st < machine::kSkinWindowStyleCount; ++st)
    {
        const int dx = kTileDstX + (static_cast<int>(st) * kTileStepX);
        Blit4bppRegion(font_page, 0, kTileSrcY, kTileDim, kTileDim, clut481,
                       static_cast<int>(st * 2U), out.rgba, dx, kTileDstY);
        ExtrudeBorder1px(out.rgba, dx, kTileDstY, kTileDim, kTileDim);
        out.panel_tiles[st] = MakeUvRect(dx, kTileDstY, kTileDim, kTileDim);
        const std::size_t cidx = kBorderOffsetBase + (st * kBorderStyleStride) + kBorderSemiOffset;
        out.panel_border_rgba[st] = PackRgba(DecodePs1Color(clut481[cidx]));
    }
    out.panel_tile = out.panel_tiles[0];

    constexpr int kCursorSrcX = 204;
    constexpr int kCursorSrcY = 156;
    constexpr int kCursorW = 24;
    constexpr int kCursorH = 12;
    constexpr int kCursorDstX = 132;
    constexpr int kCursorAltDstX = 160;
    constexpr int kCursorDstY = 4;
    constexpr int kCursorPal = 2;
    Blit4bppRegion(font_page, kCursorSrcX, kCursorSrcY, kCursorW, kCursorH, clut480, kCursorPal,
                   out.rgba, kCursorDstX, kCursorDstY);
    out.cursor = MakeUvRect(kCursorDstX, kCursorDstY, kCursorW, kCursorH);
    Blit4bppRegion(font_page, kCursorSrcX, kCursorSrcY, kCursorW, kCursorH, clut480, kCursorPal,
                   out.rgba, kCursorAltDstX, kCursorDstY);
    BoostAtlasRegion(out.rgba, kCursorAltDstX, kCursorDstY, kCursorW, kCursorH);
    out.cursor_alt = MakeUvRect(kCursorAltDstX, kCursorDstY, kCursorW, kCursorH);

    BakeFontGlyphs(font_page, clut480, out);
    BakeIcons(font_page, frame_page, clut480, out);
}

std::vector<std::int16_t> DecodeVagMono(std::span<const std::uint8_t> vag_bytes)
{
    constexpr std::uint8_t kFlagEnd = 0x01U;
    std::vector<std::int16_t> mono;
    const std::size_t block_count = vag_bytes.size() / psx::kAdpcmBlockBytes;
    mono.reserve(block_count * psx::kAdpcmBlockSamples);
    std::int16_t prev1 = 0;
    std::int16_t prev2 = 0;
    std::array<std::int16_t, psx::kAdpcmBlockSamples> decoded{};
    for (std::size_t b = 0U; b < block_count; ++b)
    {
        const std::uint8_t* blk = vag_bytes.data() + (b * psx::kAdpcmBlockBytes);
        psx::DecodeAdpcmBlock(blk, prev1, prev2, decoded);
        mono.insert(mono.end(), decoded.begin(), decoded.end());
        if ((blk[1] & kFlagEnd) != 0U)
        {
            break;
        }
    }
    return mono;
}

struct VabBankView
{
    std::span<const std::uint8_t> vh;
    std::span<const std::uint8_t> se;
    std::span<const std::uint8_t> vb;
    std::vector<std::size_t> vag_offsets;
    std::vector<std::size_t> vag_sizes;
};

void ResampleStereoIntoMix(std::span<const std::int16_t> mono, double step, float gain_l,
                           float gain_r, std::vector<float>& mix_stereo)
{
    constexpr std::size_t kMaxClipFrames = 44100U;
    if (mono.size() < 2U || step <= 0.0)
    {
        return;
    }
    const std::size_t out_frames = std::min(
        kMaxClipFrames, static_cast<std::size_t>(static_cast<double>(mono.size() - 1U) / step));
    if (out_frames == 0U)
    {
        return;
    }
    if (mix_stereo.size() < out_frames * 2U)
    {
        mix_stereo.resize(out_frames * 2U, 0.0F);
    }
    for (std::size_t f = 0U; f < out_frames; ++f)
    {
        const double pos = static_cast<double>(f) * step;
        const auto i0 = static_cast<std::size_t>(pos);
        const auto frac = static_cast<float>(pos - static_cast<double>(i0));
        const auto s0 = static_cast<float>(mono[i0]);
        const auto s1 = static_cast<float>(mono[i0 + 1U]);
        const float sample = s0 + ((s1 - s0) * frac);
        mix_stereo[(f * 2U) + 0U] += sample * gain_l;
        mix_stereo[(f * 2U) + 1U] += sample * gain_r;
    }
}

void MixVabToneLayer(const VabBankView& bank, std::size_t prog, std::size_t tone, int note,
                     int fine, std::vector<float>& mix_stereo)
{
    constexpr std::size_t kVabToneTableOff = 0x820U;
    constexpr std::size_t kVabProgStride = 0x200U;
    constexpr std::size_t kVabToneBytes = 0x20U;
    constexpr std::size_t kOffVol = 2U;
    constexpr std::size_t kOffPan = 3U;
    constexpr std::size_t kOffCenter = 4U;
    constexpr std::size_t kOffShift = 5U;
    constexpr std::size_t kOffVag = 22U;
    constexpr float kMaxMidi = 127.0F;
    constexpr float kPanScale = 128.0F;
    constexpr float kSemitoneDiv = 12.0F;
    constexpr float kFineDiv = 128.0F;
    constexpr float kMasterGain = 0.72F;
    const std::size_t toff = kVabToneTableOff + (prog * kVabProgStride) + (tone * kVabToneBytes);
    if (toff + kVabToneBytes > bank.vh.size())
    {
        return;
    }
    const std::size_t vag = core::ReadLe16(bank.vh.data() + toff + kOffVag);
    if (vag >= bank.vag_offsets.size() || bank.vag_sizes[vag] < psx::kAdpcmBlockBytes ||
        bank.vag_offsets[vag] + bank.vag_sizes[vag] > bank.vb.size())
    {
        return;
    }
    const std::vector<std::int16_t> mono =
        DecodeVagMono(bank.vb.subspan(bank.vag_offsets[vag], bank.vag_sizes[vag]));
    const int center = static_cast<int>(bank.vh[toff + kOffCenter]);
    const int shift = static_cast<int>(bank.vh[toff + kOffShift]);
    const float semis =
        static_cast<float>(note - center) + (static_cast<float>(fine + shift) / kFineDiv);
    const double step = std::exp2(static_cast<double>(semis / kSemitoneDiv));
    const float gain = (static_cast<float>(bank.vh[toff + kOffVol]) / kMaxMidi) * kMasterGain;
    const std::uint8_t pan = bank.vh[toff + kOffPan];
    const float gain_l = gain * (static_cast<float>(128 - static_cast<int>(pan)) / kPanScale);
    const float gain_r = gain * (static_cast<float>(pan) / kPanScale);
    ResampleStereoIntoMix(mono, step, gain_l, gain_r, mix_stereo);
}

const bof3::EmiTocEntry* FindCommonBankEntry(std::span<const bof3::EmiTocEntry> entries,
                                             std::uint32_t type) noexcept
{
    for (const bof3::EmiTocEntry& e : entries)
    {
        if (e.load_arg == kSndBankCommonLoadArg && e.type == type)
        {
            return &e;
        }
    }
    return nullptr;
}

bool LoadCommonVabBank(std::span<const std::uint8_t> first_emi,
                       std::span<const bof3::EmiTocEntry> entries, VabBankView& bank)
{
    constexpr std::size_t kVabHeaderMin = 0x820U;
    constexpr std::size_t kVabOffProgs = 18U;
    constexpr std::size_t kVabOffVags = 22U;
    constexpr std::size_t kVabProgStride = 0x200U;
    constexpr std::size_t kVabVagTableEntries = 256U;
    constexpr std::size_t kVabVagSizeShift = 3U;
    const bof3::EmiTocEntry* vh_e = FindCommonBankEntry(entries, kEmiTypeVabHeader);
    const bof3::EmiTocEntry* se_e = FindCommonBankEntry(entries, kEmiTypeSeTable);
    const bof3::EmiTocEntry* vb_e = FindCommonBankEntry(entries, kEmiTypeVabBody);
    if (vh_e == nullptr || se_e == nullptr || vb_e == nullptr || vh_e->size < kVabHeaderMin)
    {
        return false;
    }
    bank.vh = first_emi.subspan(vh_e->data_offset, vh_e->size);
    bank.se = first_emi.subspan(se_e->data_offset, se_e->size);
    bank.vb = first_emi.subspan(vb_e->data_offset, vb_e->size);
    const std::size_t progs = core::ReadLe16(bank.vh.data() + kVabOffProgs);
    const std::size_t vags = core::ReadLe16(bank.vh.data() + kVabOffVags);
    const std::size_t vag_table_off = kVabHeaderMin + (progs * kVabProgStride);
    if (vag_table_off + (kVabVagTableEntries * 2U) > bank.vh.size())
    {
        return false;
    }
    bank.vag_sizes.assign(kVabVagTableEntries, 0U);
    bank.vag_offsets.assign(kVabVagTableEntries, 0U);
    std::size_t cur = 0U;
    for (std::size_t i = 0U; i < kVabVagTableEntries; ++i)
    {
        bank.vag_sizes[i] =
            static_cast<std::size_t>(core::ReadLe16(bank.vh.data() + vag_table_off + (i * 2U)))
            << kVabVagSizeShift;
        if (i <= vags)
        {
            bank.vag_offsets[i] = cur;
            cur += bank.vag_sizes[i];
        }
    }
    return true;
}

void BakeSingleMenuSfx(const VabBankView& bank, std::size_t se_id, machine::SkinSfxClip& clip)
{
    constexpr std::size_t kVabHeaderMin = 0x820U;
    constexpr std::size_t kVabProgStride = 0x200U;
    constexpr std::size_t kVabToneBytes = 0x20U;
    constexpr std::size_t kSeRecordBytes = 4U;
    constexpr std::uint8_t kProgMask = 0x7FU;
    constexpr unsigned kToneShift = 4U;
    constexpr unsigned kLayerShift = 5U;
    constexpr std::uint8_t kLayerMask = 0x03U;
    constexpr std::size_t kOffMinNote = 6U;
    constexpr std::size_t kOffShiftByte = 5U;
    const std::size_t rec_off = se_id * kSeRecordBytes;
    if (rec_off + kSeRecordBytes > bank.se.size())
    {
        return;
    }
    const std::size_t prog = bank.se[rec_off + 1U] & kProgMask;
    const auto base_tone = static_cast<std::size_t>(bank.se[rec_off + 2U] >> kToneShift);
    const auto layers =
        static_cast<std::size_t>((bank.se[rec_off + 3U] >> kLayerShift) & kLayerMask);
    const std::size_t base_toff =
        kVabHeaderMin + (prog * kVabProgStride) + (base_tone * kVabToneBytes);
    if (base_toff + kVabToneBytes > bank.vh.size())
    {
        return;
    }
    const int note = static_cast<int>(bank.vh[base_toff + kOffMinNote]);
    const int fine = static_cast<int>(bank.vh[base_toff + kOffShiftByte]);
    std::vector<float> mix;
    for (std::size_t l = 0U; l <= layers; ++l)
    {
        MixVabToneLayer(bank, prog, base_tone + l, note, fine, mix);
    }
    if (mix.empty())
    {
        return;
    }
    clip.sample_rate = machine::kSkinSfxSampleRate;
    clip.pcm.resize(mix.size());
    for (std::size_t s = 0U; s < mix.size(); ++s)
    {
        clip.pcm[s] = core::Clamp16(static_cast<int>(std::lround(mix[s])));
    }
}

void BakeCommonMenuSfx(std::span<const std::uint8_t> first_emi,
                       std::span<const bof3::EmiTocEntry> entries, machine::BakedUiSkin& out)
{
    VabBankView bank;
    if (!LoadCommonVabBank(first_emi, entries, bank))
    {
        return;
    }
    constexpr std::array<std::size_t, machine::kSkinSfxCount> kSeIds = {0U, 1U, 2U, 3U, 4U, 6U, 7U};
    for (std::size_t idx = 0U; idx < machine::kSkinSfxCount; ++idx)
    {
        BakeSingleMenuSfx(bank, kSeIds[idx], out.sfx[idx]);
    }
}

std::uint64_t CombineSkinHashes(std::uint64_t first_hash,
                                std::span<const std::uint8_t> start_emi) noexcept
{
    if (start_emi.empty())
    {
        return first_hash;
    }
    constexpr std::uint64_t kMixPrime = 0x9E3779B97F4A7C15ULL;
    constexpr unsigned kMixShiftLeft = 6U;
    constexpr unsigned kMixShiftRight = 2U;
    const std::uint64_t start_hash = core::Fnv1a64(start_emi);
    return first_hash ^ (start_hash + kMixPrime + (first_hash << kMixShiftLeft) +
                         (first_hash >> kMixShiftRight));
}

class CBof3UiSkinProvider final : public machine::IUiSkinProvider
{
public:
    [[nodiscard]] std::optional<std::uint64_t> SourceHash(psx::IDiscSource& disc) const override
    {
        const auto first = disc.ReadFile(kFirstEmiPath);
        if (!first || first->empty())
        {
            return std::nullopt;
        }
        const auto start = disc.ReadFile(kStartEmiPath);
        const std::span<const std::uint8_t> start_span =
            start ? std::span<const std::uint8_t>(*start) : std::span<const std::uint8_t>{};
        return CombineSkinHashes(core::Fnv1a64(*first), start_span);
    }

    [[nodiscard]] bool Bake(psx::IDiscSource& disc, machine::BakedUiSkin& out) const override
    {
        const auto first = disc.ReadFile(kFirstEmiPath);
        if (!first || first->empty())
        {
            return false;
        }
        const auto start = disc.ReadFile(kStartEmiPath);
        const std::span<const std::uint8_t> start_span =
            start ? std::span<const std::uint8_t>(*start) : std::span<const std::uint8_t>{};
        return bof3::BakeBof3UiSkin(*first, start_span, out);
    }
};

bof3::EmiLoader* s_active_loader = nullptr;

bof3::EmiLoader& DefaultLoader()
{
    static bof3::EmiLoader s_default;
    return s_default;
}

bool TransferCoversCode(const machine::ProgramImage& image, std::uint32_t destination,
                        std::uint32_t size)
{
    if (!image.HasCodeRange())
    {
        return true;
    }
    const std::uint64_t end = static_cast<std::uint64_t>(destination) + size;
    return destination <= image.code_begin && static_cast<std::uint64_t>(image.code_end) <= end;
}

}

// NOLINTBEGIN(readability-identifier-naming)
extern "C" int Port_ActivateOverlay(std::uint32_t load_arg, std::uint32_t first_word,
                                    std::uint32_t bytes_left)
{
    if (bof3::EmiLoader* loader = bof3::EmiLoader::Active())
    {
        return loader->OnLoadEntry(load_arg, first_word, bytes_left);
    }
    return 0;
}

// NOLINTEND(readability-identifier-naming)

namespace bof3
{

EmiLoader* EmiLoader::Active() noexcept
{
    return s_active_loader;
}

EmiLoader* EmiLoader::SetActive(EmiLoader* loader) noexcept
{
    EmiLoader* prev = s_active_loader;
    s_active_loader = loader;
    return prev;
}

void EmiLoader::ForgetClamped(std::uint32_t destination, std::uint32_t size) const
{
    constexpr std::uint64_t kRamEnd = static_cast<std::uint64_t>(psx::kRamBase) + psx::kRamSize;
    if (destination < psx::kRamBase || destination >= kRamEnd || size == 0 || m_registry == nullptr)
    {
        return;
    }
    const std::uint64_t end =
        std::min<std::uint64_t>(static_cast<std::uint64_t>(destination) + size, kRamEnd);
    m_registry->ForgetOverlapping(destination, static_cast<std::uint32_t>(end));
}

int EmiLoader::OnLoadEntry(std::uint32_t load_arg, std::uint32_t first_word,
                           std::uint32_t bytes_left)
{
    if (m_registry == nullptr || m_bindings.step == nullptr)
    {
        return 0;
    }
    bool evicted = false;
    if (*m_bindings.step == 0U)
    {
        m_entry_image = nullptr;
        m_registry->SetPendingTransferImage(std::nullopt);
        const std::size_t installed_before = m_registry->Installed().size();
        ForgetClamped(load_arg, bytes_left);
        evicted = m_registry->Installed().size() != installed_before;
        SelectEntryCandidate(load_arg, first_word, bytes_left);
    }

    if (m_entry_image == nullptr)
    {
        if (evicted)
        {
            m_registry->NotifyChanged();
        }
        return 0;
    }

    if (bytes_left <= kEmiSectorBytes)
    {
        m_registry->Activate(*m_entry_image);
        m_entry_image = nullptr;
        m_registry->SetPendingTransferImage(std::nullopt);
        m_registry->NotifyChanged();
    }
    return 0;
}

void EmiLoader::SelectEntryCandidate(std::uint32_t load_arg, std::uint32_t first_word,
                                     std::uint32_t bytes_left)
{
    const machine::ProgramImage* candidate = m_registry->Find(load_arg, first_word);
    if (candidate == nullptr)
    {
        return;
    }
    if (TransferCoversCode(*candidate, load_arg, bytes_left))
    {
        m_entry_image = candidate;
        m_registry->SetPendingTransferImage(m_registry->ImageIndex(*candidate));
        return;
    }
    core::Log::Warn("game",
                    "skipping overlay \"{}\" at 0x{:08X}: transfer size 0x{:X} does "
                    "not cover code [0x{:08X}, 0x{:08X})",
                    candidate->name, load_arg, bytes_left, candidate->code_begin,
                    candidate->code_end);
}

bool EmiLoader::Install(machine::OverlayRegistry& registry, psx::IDiscSource& disc,
                        const EmiLoaderBindings& bindings)
{
    disc.BindSlotLbas({bindings.slot_lbas, bindings.slot_count});

    m_registry = &registry;
    m_bindings = bindings;
    const machine::ProgramImage* exe = registry.Named(bindings.exe_image_name);
    if (exe == nullptr)
    {
        core::Log::Error("game",
                         "the image table has no \"{}\"; this is not the supported disc version",
                         bindings.exe_image_name);
        return false;
    }

    m_entry_image = nullptr;
    registry.SetPendingTransferImage(std::nullopt);
    SetActive(this);
    registry.Activate(*exe);
    registry.SetAfterRestore(&ResetEmiPending);
    registry.NotifyChanged();
    return true;
}

void EmiLoader::ResetPending()
{
    m_entry_image = nullptr;
    if (m_registry != nullptr)
    {
        m_registry->SetPendingTransferImage(std::nullopt);
    }
}

bool InstallEmiLoader(machine::OverlayRegistry& registry, psx::IDiscSource& disc,
                      const EmiLoaderBindings& bindings)
{
    return DefaultLoader().Install(registry, disc, bindings);
}

void ResetEmiPending()
{
    if (EmiLoader* loader = EmiLoader::Active())
    {
        loader->ResetPending();
    }
}

bool ParseEmiToc(std::span<const std::uint8_t> archive, std::vector<EmiTocEntry>& out_entries)
{
    out_entries.clear();
    if (archive.size() < kEmiSectorBytes)
    {
        return false;
    }
    const std::string_view tag(reinterpret_cast<const char*>(archive.data() + kEmiTagOffset),
                               kEmiTag.size());
    if (tag != kEmiTag)
    {
        return false;
    }
    const std::uint32_t count = core::ReadLe32(archive.data());
    constexpr std::uint32_t kMaxEntries = (kEmiSectorBytes / kEmiTocEntryBytes) - 1U;
    if (count == 0U || count > kMaxEntries)
    {
        return false;
    }
    out_entries.reserve(count);
    std::uint64_t sector = 1ULL;
    for (std::uint32_t i = 1U; i <= count; ++i)
    {
        const std::uint8_t* row =
            archive.data() + (static_cast<std::size_t>(i) * kEmiTocEntryBytes);
        EmiTocEntry e{};
        e.size = core::ReadLe32(row);
        e.load_arg = core::ReadLe32(row + kEmiOffLoadArg);
        e.first_word = core::ReadLe32(row + kEmiOffFirstWord);
        e.type = core::ReadLe16(row + kEmiOffType);
        const std::uint64_t data_offset = sector * kEmiSectorBytes;
        const std::uint64_t nsecs =
            (static_cast<std::uint64_t>(e.size) + kEmiSectorRoundMask) / kEmiSectorBytes;
        if (data_offset > archive.size() || e.size > archive.size() - data_offset ||
            data_offset > std::numeric_limits<std::uint32_t>::max())
        {
            out_entries.clear();
            return false;
        }
        e.data_offset = static_cast<std::uint32_t>(data_offset);
        out_entries.push_back(e);
        sector += nsecs;
    }
    return true;
}

const EmiTocEntry* FindTocEntry(std::span<const EmiTocEntry> entries, std::uint16_t type,
                                std::uint32_t load_arg)
{
    for (const EmiTocEntry& e : entries)
    {
        if (e.type == type && e.load_arg == load_arg)
        {
            return &e;
        }
    }
    return nullptr;
}

bool BakeBof3UiSkin(std::span<const std::uint8_t> first_emi,
                    std::span<const std::uint8_t> start_emi, machine::BakedUiSkin& out)
{
    std::vector<EmiTocEntry> entries;
    if (!ParseEmiToc(first_emi, entries))
    {
        return false;
    }
    const EmiTocEntry* font_e = FindTocEntry(entries, kEmiTypeVram, kFontTpageLoadArg);
    const EmiTocEntry* frame_e = FindTocEntry(entries, kEmiTypeVram, kFrameTpageLoadArg);
    const EmiTocEntry* clut480_e = FindTocEntry(entries, kEmiTypeRam, kClutRow480LoadArg);
    const EmiTocEntry* clut481_e = FindTocEntry(entries, kEmiTypeRam, kClutRow481LoadArg);
    VramPage4bpp font_page;
    VramPage4bpp frame_page;
    std::array<std::uint16_t, kClutColorsPerRow> clut480{};
    std::array<std::uint16_t, kClutColorsPerRow> clut481{};
    if (font_e == nullptr || frame_e == nullptr || clut480_e == nullptr || clut481_e == nullptr ||
        !UnpackVramEntry(first_emi, *font_e, font_page) ||
        !UnpackVramEntry(first_emi, *frame_e, frame_page) ||
        !ReadClutRow(first_emi, *clut480_e, clut480) ||
        !ReadClutRow(first_emi, *clut481_e, clut481))
    {
        return false;
    }
    out = {};
    out.width = kSkinAtlasW;
    out.height = kSkinAtlasH;
    out.source_hash = CombineSkinHashes(core::Fnv1a64(first_emi), start_emi);
    out.rgba.assign(static_cast<std::size_t>(kSkinAtlasW) * static_cast<std::size_t>(kSkinAtlasH) *
                        kRgbaBytes,
                    0U);
    BakeOrnateNineSlice(frame_page, clut481, out);
    BakeFontAndSprites(font_page, frame_page, clut480, clut481, out);
    if (!start_emi.empty())
    {
        std::vector<EmiTocEntry> start_entries;
        if (ParseEmiToc(start_emi, start_entries))
        {
            const EmiTocEntry* win_e =
                FindTocEntry(start_entries, kEmiTypeVram, kWindowTpageLoadArg);
            VramPage4bpp win_page;
            if (win_e != nullptr && UnpackVramEntry(start_emi, *win_e, win_page))
            {
                BakeWindowFramePieces(win_page, clut481, out);
            }
        }
    }
    BakeCommonMenuSfx(first_emi, entries, out);
    return out.Valid();
}

bool BakeFirstEmiSkin(std::span<const std::uint8_t> first_emi, machine::BakedUiSkin& out)
{
    return BakeBof3UiSkin(first_emi, {}, out);
}

const machine::IUiSkinProvider& Bof3UiSkinProvider()
{
    static const CBof3UiSkinProvider s_provider;
    return s_provider;
}

}
