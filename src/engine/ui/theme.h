#pragma once

#include "engine/ui/draw_backend.h"
#include "machine/ui_skin.h"

#include <array>

namespace engine::ui
{
class SkinAtlas;
}

namespace engine::theme
{
inline constexpr ui::Color4 kBackdrop{0.055F, 0.063F, 0.075F, 0.86F};
inline constexpr ui::Color4 kBackdropOpaque{0.055F, 0.063F, 0.075F, 1.0F};
inline constexpr ui::Color4 kRail{0.078F, 0.086F, 0.102F, 0.98F};
inline constexpr ui::Color4 kCard{0.102F, 0.114F, 0.133F, 0.98F};
inline constexpr ui::Color4 kCardHover{0.133F, 0.149F, 0.176F, 1.0F};
inline constexpr ui::Color4 kCardActive{0.165F, 0.184F, 0.220F, 1.0F};
inline constexpr ui::Color4 kBorder{0.173F, 0.188F, 0.224F, 1.0F};
inline constexpr ui::Color4 kAccent{0.784F, 0.737F, 0.659F, 1.0F};
inline constexpr ui::Color4 kAccentTint{0.784F, 0.737F, 0.659F, 0.12F};
inline constexpr ui::Color4 kTextPrimary{0.918F, 0.925F, 0.937F, 1.0F};
inline constexpr ui::Color4 kTextSecondary{0.580F, 0.604F, 0.651F, 1.0F};
inline constexpr ui::Color4 kTextMuted{0.420F, 0.447F, 0.498F, 1.0F};
inline constexpr ui::Color4 kDanger{0.722F, 0.353F, 0.353F, 1.0F};
inline constexpr ui::Color4 kDangerFill{0.275F, 0.133F, 0.141F, 0.92F};
inline constexpr ui::Color4 kDangerHover{0.369F, 0.173F, 0.184F, 1.0F};

inline constexpr ui::Color4 kGameBackdrop{0.067F, 0.094F, 0.169F, 0.92F};
inline constexpr ui::Color4 kGameRail{0.086F, 0.122F, 0.220F, 0.96F};
inline constexpr ui::Color4 kGameCard{0.110F, 0.153F, 0.275F, 0.96F};
inline constexpr ui::Color4 kGameCardActive{0.169F, 0.231F, 0.384F, 1.0F};
inline constexpr ui::Color4 kGameBorder{0.490F, 0.431F, 0.294F, 1.0F};
inline constexpr ui::Color4 kGameAccent{0.918F, 0.808F, 0.510F, 1.0F};
inline constexpr ui::Color4 kGameAccentTint{0.918F, 0.808F, 0.510F, 0.16F};
inline constexpr ui::Color4 kGameTextPrimary{0.965F, 0.953F, 0.910F, 1.0F};
inline constexpr ui::Color4 kGameTextSecondary{0.710F, 0.741F, 0.820F, 1.0F};
inline constexpr ui::Color4 kGameTextMuted{0.451F, 0.490F, 0.588F, 1.0F};

inline constexpr ui::Color4 kGameNativeBackdrop{0.094F, 0.098F, 0.086F, 0.94F};
inline constexpr ui::Color4 kGameNativeRail{0.145F, 0.145F, 0.118F, 0.96F};
inline constexpr ui::Color4 kGameNativeCard{0.196F, 0.196F, 0.157F, 0.95F};
inline constexpr ui::Color4 kGameNativeCardActive{0.286F, 0.278F, 0.212F, 1.0F};
inline constexpr ui::Color4 kGameNativeBorder{0.620F, 0.592F, 0.467F, 1.0F};
inline constexpr ui::Color4 kGameNativeGold{0.953F, 0.867F, 0.369F, 1.0F};

struct UiTheme
{
    bool game_skin = false;
    bool game_style = false;
    float anim_time_sec = 0.0F;
    ui::Color4 backdrop = kBackdrop;
    ui::Color4 rail = kRail;
    ui::Color4 card = kCard;
    ui::Color4 card_active = kCardActive;
    ui::Color4 border = kBorder;
    ui::Color4 accent = kAccent;
    ui::Color4 accent_tint = kAccentTint;
    ui::Color4 text_primary = kTextPrimary;
    ui::Color4 text_secondary = kTextSecondary;
    ui::Color4 text_muted = kTextMuted;
    ui::Color4 danger = kDanger;

    ui::TextureHandle skin_tex = ui::kInvalidTexture;
    ui::NineSlice frame{};
    machine::SkinWindowFrame window_frame{};
    machine::SkinUvRect scrollbar_thumb{};
    machine::SkinUvRect panel_tile{};
    std::array<machine::SkinUvRect, machine::kSkinWindowStyleCount> panel_tiles{};
    machine::SkinUvRect cursor{};
    machine::SkinUvRect cursor_alt{};
    std::array<machine::SkinUvRect, machine::kSkinPsButtonCount> ps_buttons{};
    std::array<machine::SkinGlyph, machine::kSkinAsciiCount> font_ascii{};
    std::array<machine::SkinUvRect, machine::kSkinSymbolCount> font_symbols{};
    std::array<machine::SkinUvRect, machine::kSkinIcon8Count> icons8{};
    std::array<machine::SkinUvRect, machine::kSkinIcon16Count> icons16{};

    [[nodiscard]] bool HasSkin() const noexcept
    {
        return game_skin && skin_tex != ui::kInvalidTexture;
    }

    [[nodiscard]] bool HasGameStyle() const noexcept { return game_style && HasSkin(); }

    [[nodiscard]] bool HasGameFont() const noexcept
    {
        return HasGameStyle() &&
               font_ascii[static_cast<std::size_t>('A') - machine::kSkinAsciiStart].Valid();
    }
};

[[nodiscard]] inline UiTheme MakeNeutralTheme() noexcept
{
    return UiTheme{};
}

[[nodiscard]] UiTheme MakeGameTheme(const ui::SkinAtlas* skin, bool game_style = true,
                                    float anim_time_sec = 0.0F) noexcept;

}
