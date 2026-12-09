#pragma once

#include "engine/ui/backend.h"

#include <cstdint>
#include <stb_rect_pack.h>
#include <stb_truetype.h>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace engine::ui
{

struct BakedGlyph
{
    float x0 = 0.0F;
    float y0 = 0.0F;
    float x1 = 0.0F;
    float y1 = 0.0F;
    float u0 = 0.0F;
    float v0 = 0.0F;
    float u1 = 0.0F;
    float v1 = 0.0F;
    float advance_x = 0.0F;
    bool visible = false;
};

class FontAtlas
{
public:
    FontAtlas() = default;

    [[nodiscard]] bool Init();

    void Reset() noexcept;

    [[nodiscard]] bool Ready() const noexcept { return m_ready; }

    [[nodiscard]] Vec2 MeasureText(std::string_view text, float size, bool bold) const;
    [[nodiscard]] const BakedGlyph* GetGlyph(char32_t cp, float baked_size, bool bold);

    [[nodiscard]] int Width() const noexcept { return m_width; }

    [[nodiscard]] int Height() const noexcept { return m_height; }

    [[nodiscard]] std::uint32_t Generation() const noexcept { return m_generation; }

    [[nodiscard]] bool Dirty() const noexcept { return m_dirty; }

    void ClearDirty() noexcept { m_dirty = false; }

    [[nodiscard]] Vec2 WhiteUv() const noexcept
    {
        constexpr float kHalf = 0.5F;
        return {kHalf / static_cast<float>(m_width), kHalf / static_cast<float>(m_height)};
    }

    [[nodiscard]] CpuTextureView TextureView() const noexcept
    {
        return {m_pixels.data(), m_width, m_height, false};
    }

    [[nodiscard]] const std::vector<std::uint8_t>& Pixels() const noexcept { return m_pixels; }

    [[nodiscard]] static float QuantizeSize(float size) noexcept;
    [[nodiscard]] static char32_t NextCodepoint(std::string_view text, std::size_t& pos) noexcept;

private:
    struct FaceKey
    {
        int size_px = 0;
        bool bold = false;

        bool operator==(const FaceKey& other) const noexcept = default;
    };

    struct FaceKeyHash
    {
        std::size_t operator()(const FaceKey& k) const noexcept
        {
            return (static_cast<std::size_t>(k.size_px) << 1U) | (k.bold ? 1U : 0U);
        }
    };

    struct BakedFace
    {
        float size_px = 0.0F;
        float ascent = 0.0F;
        float base_scale = 0.0F;
        float icon_scale = 0.0F;
        std::unordered_map<char32_t, BakedGlyph> glyphs;
    };

    [[nodiscard]] const stbtt_fontinfo& BaseFont(bool bold) const noexcept
    {
        return bold ? m_semibold : m_regular;
    }

    [[nodiscard]] bool PickGlyphSource(char32_t cp, bool bold, const stbtt_fontinfo*& out_info,
                                       int& out_glyph_idx, bool& out_is_icon) const noexcept;
    [[nodiscard]] float GlyphAdvance(char32_t cp, bool bold, float base_scale,
                                     float icon_scale) const noexcept;
    BakedFace& GetOrCreateFace(float baked_size, bool bold);
    bool PackRect(int w, int h, int& out_x, int& out_y);
    bool GrowAtlasHeight();
    void BlitAlphaToAtlas(int dst_x, int dst_y, int w, int h, const std::uint8_t* alpha);
    void BakeGlyphBitmap(const stbtt_fontinfo* info, int glyph_idx, const BakedFace& face,
                         bool is_icon, BakedGlyph& g);
    void InitWhiteBlock();

    std::vector<std::uint8_t> m_regular_ttf;
    std::vector<std::uint8_t> m_semibold_ttf;
    std::vector<std::uint8_t> m_icons_ttf;
    stbtt_fontinfo m_regular{};
    stbtt_fontinfo m_semibold{};
    stbtt_fontinfo m_icons{};

    int m_width = 0;
    int m_height = 0;
    int m_band_y = 0;
    std::vector<std::uint8_t> m_pixels;
    std::vector<stbrp_node> m_pack_nodes;
    stbrp_context m_pack_ctx{};
    std::unordered_map<FaceKey, BakedFace, FaceKeyHash> m_faces;
    std::uint32_t m_generation = 0U;
    bool m_dirty = false;
    bool m_ready = false;
};

} // namespace engine::ui
