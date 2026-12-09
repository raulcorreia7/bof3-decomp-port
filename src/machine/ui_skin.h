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

struct BakedUiSkin
{
    int width = 0;
    int height = 0;
    std::uint64_t source_hash = 0U;
    std::vector<std::uint8_t> rgba;
    SkinUvRect panel_tile{};
    SkinNineSlice frame{};
    SkinUvRect cursor{};
    // Order: Circle (0), Cross (1), Triangle (2), Square (3).
    std::array<SkinUvRect, kSkinPsButtonCount> ps_buttons{};
    std::array<SkinUvRect, kSkinAsciiCount> font_ascii{};

    [[nodiscard]] bool Valid() const noexcept
    {
        return width > 0 && height > 0 && !rgba.empty() && frame.Valid();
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
