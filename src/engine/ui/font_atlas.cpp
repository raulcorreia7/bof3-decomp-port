#include "engine/ui/font_atlas.h"

#include "engine/ui/draw_backend.h"
#include "engine/ui/fonts.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <stb_rect_pack.h>
#include <stb_truetype.h>
#include <string_view>
#include <utility>
#include <vector>

namespace engine::ui
{
namespace
{
constexpr float kBaseFontPx = 17.0F;
constexpr float kPromptGlyphOffsetY = 1.0F;
constexpr float kOversampleMaxPx = 36.0F;
constexpr int kInitialAtlasW = 1024;
constexpr int kInitialAtlasH = 256;
constexpr int kMaxAtlasH = 4096;
constexpr int kGlyphPadding = 1;
constexpr int kWhiteBlockPx = 2;
constexpr std::size_t kRgbaStride = 4U;
constexpr std::size_t kAlphaChannel = 3U;

constexpr std::uint32_t kBase85Radix = 85U;
constexpr std::size_t kBase85GroupIn = 5U;
constexpr std::size_t kBase85GroupOut = 4U;
constexpr std::size_t kByteIdx3 = 3U;
constexpr std::size_t kByteIdx4 = 4U;
constexpr std::uint32_t kByteMask = 0xFFU;
constexpr unsigned kShift8 = 8U;
constexpr unsigned kShift16 = 16U;
constexpr unsigned kShift24 = 24U;

constexpr std::uint32_t kStbMagic = 0x57BC0000U;
constexpr std::size_t kStbHeaderBytes = 16U;
constexpr std::size_t kStbHeaderReservedOff = 4U;
constexpr std::size_t kStbHeaderSizeOff = 8U;
constexpr std::uint8_t kStbEnd0 = 0x05U;
constexpr std::uint8_t kStbEnd1 = 0xFAU;

std::uint32_t Decode85Byte(char ch) noexcept
{
    constexpr int kOffsetHigh = 36;
    constexpr int kOffsetLow = 35;
    const int val = static_cast<unsigned char>(ch);
    return static_cast<std::uint32_t>(ch >= '\\' ? val - kOffsetHigh : val - kOffsetLow);
}

std::vector<std::uint8_t> DecodeBase85(const char* src)
{
    const std::size_t len = std::strlen(src);
    const std::size_t out_len = ((len + kBase85GroupOut) / kBase85GroupIn) * kBase85GroupOut;
    std::vector<std::uint8_t> dst(out_len, 0U);
    std::size_t s = 0U;
    std::size_t d = 0U;
    while (s + kBase85GroupIn <= len)
    {
        std::uint32_t tmp = Decode85Byte(src[s + kByteIdx4]);
        tmp = (tmp * kBase85Radix) + Decode85Byte(src[s + kByteIdx3]);
        tmp = (tmp * kBase85Radix) + Decode85Byte(src[s + 2U]);
        tmp = (tmp * kBase85Radix) + Decode85Byte(src[s + 1U]);
        tmp = (tmp * kBase85Radix) + Decode85Byte(src[s]);
        dst[d + 0U] = static_cast<std::uint8_t>(tmp & kByteMask);
        dst[d + 1U] = static_cast<std::uint8_t>((tmp >> kShift8) & kByteMask);
        dst[d + 2U] = static_cast<std::uint8_t>((tmp >> kShift16) & kByteMask);
        dst[d + kByteIdx3] = static_cast<std::uint8_t>((tmp >> kShift24) & kByteMask);
        s += kBase85GroupIn;
        d += kBase85GroupOut;
    }
    return dst;
}

std::uint32_t ReadBe16(const std::uint8_t* p) noexcept
{
    return (static_cast<std::uint32_t>(p[0]) << kShift8) | static_cast<std::uint32_t>(p[1]);
}

std::uint32_t ReadBe24(const std::uint8_t* p) noexcept
{
    return (static_cast<std::uint32_t>(p[0]) << kShift16) | ReadBe16(p + 1);
}

std::uint32_t ReadBe32(const std::uint8_t* p) noexcept
{
    return (static_cast<std::uint32_t>(p[0]) << kShift24) | ReadBe24(p + 1);
}

struct StbDecompState
{
    std::span<const std::uint8_t> in;
    std::size_t in_pos = 0U;
    std::vector<std::uint8_t> out;
    std::size_t out_pos = 0U;
    bool error = false;

    void CopyMatch(std::size_t dist, std::size_t len)
    {
        if (dist == 0U || dist > out_pos || out_pos + len > out.size())
        {
            error = true;
            return;
        }
        std::size_t src = out_pos - dist;
        for (std::size_t i = 0U; i < len; ++i)
        {
            out[out_pos++] = out[src++];
        }
    }

    void CopyLit(std::size_t src_off, std::size_t len)
    {
        if (src_off + len > in.size() || out_pos + len > out.size())
        {
            error = true;
            return;
        }
        std::memcpy(out.data() + out_pos, in.data() + src_off, len);
        out_pos += len;
    }
};

constexpr std::size_t kTokLen3 = 3U;
constexpr std::size_t kTokLen4 = 4U;
constexpr std::size_t kTokLen5 = 5U;
constexpr std::size_t kTokLen6 = 6U;

bool StepSmallToken(StbDecompState& st, std::uint8_t b0)
{
    constexpr std::uint8_t kTagMatchShort = 0x80U;
    constexpr std::uint8_t kTagMatchMed = 0x40U;
    constexpr std::uint8_t kTagLitShort = 0x20U;
    constexpr std::uint32_t kMedBase = 0x4000U;
    const std::uint8_t* p = st.in.data() + st.in_pos;
    if (b0 >= kTagMatchShort)
    {
        st.CopyMatch(static_cast<std::size_t>(p[1]) + 1U,
                     static_cast<std::size_t>(b0 - kTagMatchShort) + 1U);
        st.in_pos += 2U;
        return true;
    }
    if (b0 >= kTagMatchMed)
    {
        st.CopyMatch(static_cast<std::size_t>(ReadBe16(p) - kMedBase) + 1U,
                     static_cast<std::size_t>(p[2]) + 1U);
        st.in_pos += kTokLen3;
        return true;
    }
    const std::size_t len = static_cast<std::size_t>(b0 - kTagLitShort) + 1U;
    st.CopyLit(st.in_pos + 1U, len);
    st.in_pos += 1U + len;
    return true;
}

bool StepLargeToken(StbDecompState& st, std::uint8_t b0)
{
    constexpr std::uint8_t kTagMatch24A = 0x18U;
    constexpr std::uint8_t kTagMatch24B = 0x10U;
    constexpr std::uint8_t kTagLitMed = 0x08U;
    constexpr std::uint8_t kTagLitLong = 0x07U;
    constexpr std::uint8_t kTagMatchLongA = 0x06U;
    constexpr std::uint8_t kTagMatchLongB = 0x04U;
    constexpr std::uint32_t kBase24A = 0x180000U;
    constexpr std::uint32_t kBase24B = 0x100000U;
    constexpr std::uint32_t kBaseLitMed = 0x0800U;
    const std::uint8_t* p = st.in.data() + st.in_pos;
    if (b0 >= kTagMatch24A)
    {
        st.CopyMatch(static_cast<std::size_t>(ReadBe24(p) - kBase24A) + 1U,
                     static_cast<std::size_t>(p[kByteIdx3]) + 1U);
        st.in_pos += kTokLen4;
        return true;
    }
    if (b0 >= kTagMatch24B)
    {
        st.CopyMatch(static_cast<std::size_t>(ReadBe24(p) - kBase24B) + 1U,
                     static_cast<std::size_t>(ReadBe16(p + kByteIdx3)) + 1U);
        st.in_pos += kTokLen5;
        return true;
    }
    if (b0 >= kTagLitMed)
    {
        const std::size_t len = static_cast<std::size_t>(ReadBe16(p) - kBaseLitMed) + 1U;
        st.CopyLit(st.in_pos + 2U, len);
        st.in_pos += 2U + len;
        return true;
    }
    if (b0 == kTagLitLong)
    {
        const std::size_t len = static_cast<std::size_t>(ReadBe16(p + 1)) + 1U;
        st.CopyLit(st.in_pos + kTokLen3, len);
        st.in_pos += kTokLen3 + len;
        return true;
    }
    if (b0 == kTagMatchLongA || b0 == kTagMatchLongB)
    {
        const bool is_a = b0 == kTagMatchLongA;
        const std::size_t len =
            (is_a ? static_cast<std::size_t>(p[kByteIdx4]) : ReadBe16(p + kByteIdx4)) + 1U;
        st.CopyMatch(static_cast<std::size_t>(ReadBe24(p + 1)) + 1U, len);
        st.in_pos += is_a ? kTokLen5 : kTokLen6;
        return true;
    }
    return false;
}

std::vector<std::uint8_t> DecodeCompressedBase85(const char* b85)
{
    const std::vector<std::uint8_t> comp = DecodeBase85(b85);
    if (comp.size() < kStbHeaderBytes || ReadBe32(comp.data()) != kStbMagic ||
        ReadBe32(comp.data() + kStbHeaderReservedOff) != 0U)
    {
        return {};
    }
    const std::uint32_t out_len = ReadBe32(comp.data() + kStbHeaderSizeOff);
    StbDecompState st{
        .in = comp, .in_pos = kStbHeaderBytes, .out = std::vector<std::uint8_t>(out_len)};
    constexpr std::uint8_t kSmallThreshold = 0x20U;
    while (!st.error && st.in_pos < comp.size())
    {
        const std::uint8_t b0 = comp[st.in_pos];
        const bool stepped =
            b0 >= kSmallThreshold ? StepSmallToken(st, b0) : StepLargeToken(st, b0);
        if (!stepped)
        {
            if (st.in_pos + 1U < comp.size() && b0 == kStbEnd0 &&
                comp[st.in_pos + 1U] == kStbEnd1 && st.out_pos == out_len)
            {
                return std::move(st.out);
            }
            return {};
        }
    }
    return {};
}

bool InitTtf(const char* b85, std::vector<std::uint8_t>& buf, stbtt_fontinfo& info)
{
    buf = DecodeCompressedBase85(b85);
    if (buf.empty())
    {
        return false;
    }
    const int offset = stbtt_GetFontOffsetForIndex(buf.data(), 0);
    return offset >= 0 && stbtt_InitFont(&info, buf.data(), offset) != 0;
}

} // namespace

float FontAtlas::QuantizeSize(float size) noexcept
{
    return std::max(1.0F, std::round(size));
}

char32_t FontAtlas::NextCodepoint(std::string_view text, std::size_t& pos) noexcept
{
    constexpr std::uint8_t kAsciiMax = 0x80U;
    constexpr std::uint8_t kLead2Mask = 0xE0U;
    constexpr std::uint8_t kLead2Tag = 0xC0U;
    constexpr std::uint8_t kLead3Mask = 0xF0U;
    constexpr std::uint8_t kLead3Tag = 0xE0U;
    constexpr std::uint8_t kLead4Mask = 0xF8U;
    constexpr std::uint8_t kLead4Tag = 0xF0U;
    constexpr std::uint8_t kData2Mask = 0x1FU;
    constexpr std::uint8_t kData3Mask = 0x0FU;
    constexpr std::uint8_t kData4Mask = 0x07U;
    constexpr std::uint8_t kContMask = 0x3FU;
    constexpr unsigned kShift6 = 6U;
    constexpr unsigned kShift12 = 12U;
    constexpr unsigned kShift18 = 18U;
    constexpr char32_t kReplacement = 0xFFFDU;

    const auto b0 = static_cast<std::uint8_t>(text[pos++]);
    if (b0 < kAsciiMax)
    {
        return b0;
    }
    if ((b0 & kLead2Mask) == kLead2Tag && pos < text.size())
    {
        const auto b1 = static_cast<std::uint8_t>(text[pos++]);
        return (static_cast<char32_t>(b0 & kData2Mask) << kShift6) | (b1 & kContMask);
    }
    if ((b0 & kLead3Mask) == kLead3Tag && pos + 1U < text.size())
    {
        const auto b1 = static_cast<std::uint8_t>(text[pos++]);
        const auto b2 = static_cast<std::uint8_t>(text[pos++]);
        return (static_cast<char32_t>(b0 & kData3Mask) << kShift12) |
               (static_cast<char32_t>(b1 & kContMask) << kShift6) | (b2 & kContMask);
    }
    if ((b0 & kLead4Mask) == kLead4Tag && pos + 2U < text.size())
    {
        const auto b1 = static_cast<std::uint8_t>(text[pos++]);
        const auto b2 = static_cast<std::uint8_t>(text[pos++]);
        const auto b3 = static_cast<std::uint8_t>(text[pos++]);
        return (static_cast<char32_t>(b0 & kData4Mask) << kShift18) |
               (static_cast<char32_t>(b1 & kContMask) << kShift12) |
               (static_cast<char32_t>(b2 & kContMask) << kShift6) | (b3 & kContMask);
    }
    return kReplacement;
}

bool FontAtlas::Init()
{
    if (!InitTtf(FontInterRegularBase85(), m_regular_ttf, m_regular) ||
        !InitTtf(FontInterSemiBoldBase85(), m_semibold_ttf, m_semibold) ||
        !InitTtf(FontPromptIconsBase85(), m_icons_ttf, m_icons))
    {
        return false;
    }
    m_width = kInitialAtlasW;
    m_height = kInitialAtlasH;
    m_band_y = 0;
    m_pixels.assign(
        static_cast<std::size_t>(m_width) * static_cast<std::size_t>(m_height) * kRgbaStride, 0U);
    m_pack_nodes.resize(static_cast<std::size_t>(m_width));
    stbrp_init_target(&m_pack_ctx, m_width, m_height, m_pack_nodes.data(),
                      static_cast<int>(m_pack_nodes.size()));
    m_faces.clear();
    m_generation = 1U;
    InitWhiteBlock();
    m_dirty = true;
    m_ready = true;
    return true;
}

void FontAtlas::Reset() noexcept
{
    std::vector<std::uint8_t>().swap(m_regular_ttf);
    std::vector<std::uint8_t>().swap(m_semibold_ttf);
    std::vector<std::uint8_t>().swap(m_icons_ttf);
    std::vector<std::uint8_t>().swap(m_pixels);
    std::vector<stbrp_node>().swap(m_pack_nodes);
    m_faces.clear();
    m_width = 0;
    m_height = 0;
    m_band_y = 0;
    m_generation = 0U;
    m_dirty = false;
    m_ready = false;
}

void FontAtlas::InitWhiteBlock()
{
    int wx = 0;
    int wy = 0;
    if (!PackRect(kWhiteBlockPx, kWhiteBlockPx, wx, wy))
    {
        return;
    }
    for (int y = 0; y < kWhiteBlockPx; ++y)
    {
        for (int x = 0; x < kWhiteBlockPx; ++x)
        {
            const std::size_t off =
                ((static_cast<std::size_t>(wy + y) * static_cast<std::size_t>(m_width)) +
                 static_cast<std::size_t>(wx + x)) *
                kRgbaStride;
            m_pixels[off + 0U] = kFullByte;
            m_pixels[off + 1U] = kFullByte;
            m_pixels[off + 2U] = kFullByte;
            m_pixels[off + kAlphaChannel] = kFullByte;
        }
    }
}

bool FontAtlas::PickGlyphSource(char32_t cp, bool bold, const stbtt_fontinfo*& out_info,
                                int& out_glyph_idx, bool& out_is_icon) const noexcept
{
    if (cp >= glyphs::kPromptRangeStart && cp <= glyphs::kPromptRangeEnd)
    {
        const int icon_idx = stbtt_FindGlyphIndex(&m_icons, static_cast<int>(cp));
        if (icon_idx != 0)
        {
            out_info = &m_icons;
            out_glyph_idx = icon_idx;
            out_is_icon = true;
            return true;
        }
    }
    const stbtt_fontinfo& base = BaseFont(bold);
    const int base_idx = stbtt_FindGlyphIndex(&base, static_cast<int>(cp));
    if (base_idx != 0)
    {
        out_info = &base;
        out_glyph_idx = base_idx;
        out_is_icon = false;
        return true;
    }
    return false;
}

float FontAtlas::GlyphAdvance(char32_t cp, bool bold, float base_scale,
                              float icon_scale) const noexcept
{
    const stbtt_fontinfo* info = nullptr;
    int glyph_idx = 0;
    bool is_icon = false;
    if (!PickGlyphSource(cp, bold, info, glyph_idx, is_icon) &&
        !PickGlyphSource(U'?', bold, info, glyph_idx, is_icon))
    {
        return 0.0F;
    }
    int adv = 0;
    int lsb = 0;
    stbtt_GetGlyphHMetrics(info, glyph_idx, &adv, &lsb);
    return static_cast<float>(adv) * (is_icon ? icon_scale : base_scale);
}

Vec2 FontAtlas::MeasureText(std::string_view text, float size, bool bold) const
{
    if (!m_ready || size <= 0.0F)
    {
        return {};
    }
    const float baked_size = QuantizeSize(size);
    const float scale = size / baked_size;
    const float base_scale = stbtt_ScaleForPixelHeight(&BaseFont(bold), baked_size);
    const float icon_scale = stbtt_ScaleForPixelHeight(&m_icons, baked_size);
    float line_w = 0.0F;
    float max_w = 0.0F;
    float total_h = size;
    std::size_t pos = 0U;
    while (pos < text.size())
    {
        const char32_t cp = NextCodepoint(text, pos);
        if (cp == U'\r')
        {
            continue;
        }
        if (cp == U'\n')
        {
            max_w = std::max(max_w, line_w);
            line_w = 0.0F;
            total_h += size;
            continue;
        }
        line_w += GlyphAdvance(cp, bold, base_scale, icon_scale) * scale;
    }
    return {std::max(max_w, line_w), total_h};
}

FontAtlas::BakedFace& FontAtlas::GetOrCreateFace(float baked_size, bool bold)
{
    const FaceKey key{static_cast<int>(baked_size), bold};
    if (const auto it = m_faces.find(key); it != m_faces.end())
    {
        return it->second;
    }
    const stbtt_fontinfo& base = BaseFont(bold);
    const float base_scale = stbtt_ScaleForPixelHeight(&base, baked_size);
    int unscaled_ascent = 0;
    int unscaled_descent = 0;
    int unscaled_gap = 0;
    stbtt_GetFontVMetrics(&base, &unscaled_ascent, &unscaled_descent, &unscaled_gap);
    BakedFace face{};
    face.size_px = baked_size;
    face.ascent = std::ceil(static_cast<float>(unscaled_ascent) * base_scale);
    face.base_scale = base_scale;
    face.icon_scale = stbtt_ScaleForPixelHeight(&m_icons, baked_size);
    return m_faces.emplace(key, std::move(face)).first->second;
}

bool FontAtlas::GrowAtlasHeight()
{
    if (m_height >= kMaxAtlasH)
    {
        return false;
    }
    const int old_h = m_height;
    m_height *= 2;
    m_pixels.resize(
        static_cast<std::size_t>(m_width) * static_cast<std::size_t>(m_height) * kRgbaStride, 0U);
    constexpr float kHalf = 0.5F;
    for (auto& [key, face] : m_faces)
    {
        (void)key;
        for (auto& [cp, g] : face.glyphs)
        {
            (void)cp;
            g.v0 *= kHalf;
            g.v1 *= kHalf;
        }
    }
    m_band_y = old_h;
    m_pack_nodes.assign(static_cast<std::size_t>(m_width), stbrp_node{});
    stbrp_init_target(&m_pack_ctx, m_width, m_height - m_band_y, m_pack_nodes.data(),
                      static_cast<int>(m_pack_nodes.size()));
    ++m_generation;
    m_dirty = true;
    return true;
}

bool FontAtlas::PackRect(int w, int h, int& out_x, int& out_y)
{
    stbrp_rect rect{};
    rect.w = w + kGlyphPadding;
    rect.h = h + kGlyphPadding;
    if (stbrp_pack_rects(&m_pack_ctx, &rect, 1) == 0)
    {
        if (!GrowAtlasHeight() || stbrp_pack_rects(&m_pack_ctx, &rect, 1) == 0)
        {
            return false;
        }
    }
    out_x = rect.x;
    out_y = m_band_y + rect.y;
    return true;
}

void FontAtlas::BlitAlphaToAtlas(int dst_x, int dst_y, int w, int h, const std::uint8_t* alpha)
{
    for (int y = 0; y < h; ++y)
    {
        for (int x = 0; x < w; ++x)
        {
            const std::size_t dst_off =
                ((static_cast<std::size_t>(dst_y + y) * static_cast<std::size_t>(m_width)) +
                 static_cast<std::size_t>(dst_x + x)) *
                kRgbaStride;
            m_pixels[dst_off + 0U] = kFullByte;
            m_pixels[dst_off + 1U] = kFullByte;
            m_pixels[dst_off + 2U] = kFullByte;
            m_pixels[dst_off + kAlphaChannel] =
                alpha[(static_cast<std::size_t>(y) * static_cast<std::size_t>(w)) +
                      static_cast<std::size_t>(x)];
        }
    }
    m_dirty = true;
}

void FontAtlas::BakeGlyphBitmap(const stbtt_fontinfo* info, int glyph_idx, const BakedFace& face,
                                bool is_icon, BakedGlyph& g)
{
    const float layout_scale = is_icon ? face.icon_scale : face.base_scale;
    const int oversample_h = face.size_px <= kOversampleMaxPx ? 2 : 1;
    const float raster_scale_x = layout_scale * static_cast<float>(oversample_h);
    int x0 = 0;
    int y0 = 0;
    int x1 = 0;
    int y1 = 0;
    stbtt_GetGlyphBitmapBox(info, glyph_idx, raster_scale_x, layout_scale, &x0, &y0, &x1, &y1);
    if (x0 == x1 || y0 == y1)
    {
        return;
    }
    const int w = x1 - x0 + oversample_h - 1;
    const int h = y1 - y0;
    int px = 0;
    int py = 0;
    if (!PackRect(w, h, px, py))
    {
        return;
    }
    std::vector<std::uint8_t> bmp(static_cast<std::size_t>(w) * static_cast<std::size_t>(h), 0U);
    float sub_x = 0.0F;
    float sub_y = 0.0F;
    stbtt_MakeGlyphBitmapSubpixelPrefilter(info, bmp.data(), w, h, w, raster_scale_x, layout_scale,
                                           0.0F, 0.0F, oversample_h, 1, &sub_x, &sub_y, glyph_idx);
    BlitAlphaToAtlas(px, py, w, h, bmp.data());
    constexpr float kHalf = 0.5F;
    const float icon_off_y =
        is_icon ? std::floor((kPromptGlyphOffsetY * (face.size_px / kBaseFontPx)) + kHalf) : 0.0F;
    const float off_y = icon_off_y + sub_y + std::round(face.ascent);
    const float recip_h = 1.0F / static_cast<float>(oversample_h);
    g.x0 = (static_cast<float>(x0) * recip_h) + sub_x;
    g.y0 = static_cast<float>(y0) + off_y;
    g.x1 = (static_cast<float>(x0 + w) * recip_h) + sub_x;
    g.y1 = static_cast<float>(y0 + h) + off_y;
    const float inv_w = 1.0F / static_cast<float>(m_width);
    const float inv_h = 1.0F / static_cast<float>(m_height);
    g.u0 = static_cast<float>(px) * inv_w;
    g.v0 = static_cast<float>(py) * inv_h;
    g.u1 = static_cast<float>(px + w) * inv_w;
    g.v1 = static_cast<float>(py + h) * inv_h;
    g.visible = true;
}

const BakedGlyph* FontAtlas::GetGlyph(char32_t cp, float baked_size, bool bold)
{
    if (!m_ready)
    {
        return nullptr;
    }
    BakedFace& face = GetOrCreateFace(baked_size, bold);
    if (const auto it = face.glyphs.find(cp); it != face.glyphs.end())
    {
        return &it->second;
    }
    const stbtt_fontinfo* info = nullptr;
    int glyph_idx = 0;
    bool is_icon = false;
    if (!PickGlyphSource(cp, bold, info, glyph_idx, is_icon) &&
        !PickGlyphSource(U'?', bold, info, glyph_idx, is_icon))
    {
        return nullptr;
    }
    const float layout_scale = is_icon ? face.icon_scale : face.base_scale;
    int adv = 0;
    int lsb = 0;
    stbtt_GetGlyphHMetrics(info, glyph_idx, &adv, &lsb);
    BakedGlyph g{};
    g.advance_x = static_cast<float>(adv) * layout_scale;
    BakeGlyphBitmap(info, glyph_idx, face, is_icon, g);
    return &face.glyphs.emplace(cp, g).first->second;
}

} // namespace engine::ui
