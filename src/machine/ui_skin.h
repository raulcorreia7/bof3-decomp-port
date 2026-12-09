#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace psx
{
class IDiscSource;
}

namespace machine
{

inline constexpr std::size_t kSkinPsButtonCount = 4U;
inline constexpr std::size_t kSkinAsciiStart = 0x20U;
inline constexpr std::size_t kSkinAsciiCount = 96U;
inline constexpr std::size_t kSkinSymbolCount = 8U;
inline constexpr std::size_t kSkinWindowStyleCount = 4U;
inline constexpr std::size_t kSkinIcon8Count = 23U;
inline constexpr std::size_t kSkinIcon16Count = 21U;
inline constexpr std::size_t kSkinSfxCount = 7U;
inline constexpr std::uint32_t kSkinSfxSampleRate = 44100U;

enum class SkinSfxId : std::uint8_t
{
    Move = 0,
    Toggle = 1,
    Open = 2,
    Confirm = 3,
    Decide = 4,
    Cancel = 5,
    Error = 6,
    Count = 7,
};

struct SkinUvRect
{
    float u0 = 0.0F;
    float v0 = 0.0F;
    float u1 = 0.0F;
    float v1 = 0.0F;
    int width = 0;
    int height = 0;

    [[nodiscard]] bool Valid() const noexcept { return width > 0 && height > 0; }
};

struct SkinGlyph
{
    SkinUvRect uv{};
    std::int8_t bearing_x = 0;
    std::uint8_t advance = 8U;
    std::uint8_t ink_w = 0U;

    [[nodiscard]] bool Valid() const noexcept { return uv.Valid(); }
};

struct SkinNineSlice
{
    float u0 = 0.0F;
    float v0 = 0.0F;
    float u1 = 0.0F;
    float v1 = 0.0F;
    float inner_u0 = 0.0F;
    float inner_v0 = 0.0F;
    float inner_u1 = 0.0F;
    float inner_v1 = 0.0F;
    float border_l = 0.0F;
    float border_t = 0.0F;
    float border_r = 0.0F;
    float border_b = 0.0F;

    [[nodiscard]] bool Valid() const noexcept { return u1 > u0 && v1 > v0; }
};

struct SkinWindowFrame
{
    SkinUvRect tl{};
    SkinUvRect t{};
    SkinUvRect tr{};
    SkinUvRect l{};
    SkinUvRect fill{};
    SkinUvRect r{};
    SkinUvRect bl{};
    SkinUvRect b{};
    SkinUvRect br{};

    [[nodiscard]] bool Valid() const noexcept
    {
        return tl.Valid() && t.Valid() && tr.Valid() && l.Valid() && r.Valid() && bl.Valid() &&
               b.Valid() && br.Valid();
    }
};

struct SkinSfxClip
{
    std::uint32_t sample_rate = kSkinSfxSampleRate;
    std::vector<std::int16_t> pcm;

    [[nodiscard]] bool Valid() const noexcept { return sample_rate > 0U && !pcm.empty(); }
};

struct BakedUiSkin
{
    int width = 0;
    int height = 0;
    std::uint64_t source_hash = 0U;
    std::vector<std::uint8_t> rgba;
    SkinUvRect panel_tile{};
    std::array<SkinUvRect, kSkinWindowStyleCount> panel_tiles{};
    std::array<std::uint32_t, kSkinWindowStyleCount> panel_border_rgba{};
    SkinNineSlice frame{};
    SkinWindowFrame window_frame{};
    SkinUvRect scrollbar_thumb{};
    SkinUvRect cursor{};
    SkinUvRect cursor_alt{};
    std::array<SkinUvRect, kSkinPsButtonCount> ps_buttons{};
    std::array<SkinGlyph, kSkinAsciiCount> font_ascii{};
    std::array<SkinUvRect, kSkinSymbolCount> font_symbols{};
    std::array<SkinUvRect, kSkinIcon8Count> icons8{};
    std::array<SkinUvRect, kSkinIcon16Count> icons16{};
    std::array<SkinSfxClip, kSkinSfxCount> sfx{};

    [[nodiscard]] bool Valid() const noexcept
    {
        return width > 0 && height > 0 && !rgba.empty() && frame.Valid();
    }

    [[nodiscard]] std::size_t SfxBytes() const noexcept
    {
        std::size_t total = 0U;
        for (const SkinSfxClip& clip : sfx)
        {
            total += clip.pcm.size() * sizeof(std::int16_t);
        }
        return total;
    }
};

class IUiSkinProvider
{
public:
    virtual ~IUiSkinProvider() = default;

    [[nodiscard]] virtual std::optional<std::uint64_t> SourceHash(psx::IDiscSource& disc) const = 0;
    [[nodiscard]] virtual bool Bake(psx::IDiscSource& disc, BakedUiSkin& out) const = 0;
};

} // namespace machine
