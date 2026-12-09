#pragma once

#include "engine/ui/backend.h"
#include "machine/ui_skin.h"

#include <array>

namespace engine::ui
{
class SkinAtlas;
}

namespace engine::theme
{
inline constexpr ui::Color4 kBackdrop{0.055F, 0.063F, 0.075F, 0.86F}; // #0E1013
inline constexpr ui::Color4 kBackdropOpaque{0.055F, 0.063F, 0.075F, 1.0F}; // #0E1013
inline constexpr ui::Color4 kRail{0.078F, 0.086F, 0.102F, 0.98F}; // #14161A
inline constexpr ui::Color4 kCard{0.102F, 0.114F, 0.133F, 0.98F}; // #1A1D22
inline constexpr ui::Color4 kCardHover{0.133F, 0.149F, 0.176F, 1.0F}; // #22262D
inline constexpr ui::Color4 kCardActive{0.165F, 0.184F, 0.220F, 1.0F}; // #2A2F38
inline constexpr ui::Color4 kBorder{0.173F, 0.188F, 0.224F, 1.0F}; // #2C3039
inline constexpr ui::Color4 kAccent{0.784F, 0.737F, 0.659F, 1.0F}; // #C8BCA8
inline constexpr ui::Color4 kAccentTint{0.784F, 0.737F, 0.659F, 0.12F}; // #C8BCA8 @ 12%
inline constexpr ui::Color4 kTextPrimary{0.918F, 0.925F, 0.937F, 1.0F}; // #EAECEF
inline constexpr ui::Color4 kTextSecondary{0.580F, 0.604F, 0.651F, 1.0F}; // #949AA6
inline constexpr ui::Color4 kTextMuted{0.420F, 0.447F, 0.498F, 1.0F}; // #6B727F
inline constexpr ui::Color4 kDanger{0.722F, 0.353F, 0.353F, 1.0F}; // #B85A5A
inline constexpr ui::Color4 kDangerFill{0.275F, 0.133F, 0.141F, 0.92F}; // #462224
inline constexpr ui::Color4 kDangerHover{0.369F, 0.173F, 0.184F, 1.0F}; // #5E2C2F

// BoF III game-theme palette (paired with FIRST.EMI frame/tile/cursor/PS glyphs).
inline constexpr ui::Color4 kGameBackdrop{0.067F, 0.094F, 0.169F, 0.92F}; // #11182B
inline constexpr ui::Color4 kGameRail{0.086F, 0.122F, 0.220F, 0.96F}; // #161F38
inline constexpr ui::Color4 kGameCard{0.110F, 0.153F, 0.275F, 0.96F}; // #1C2746
inline constexpr ui::Color4 kGameCardActive{0.169F, 0.231F, 0.384F, 1.0F}; // #2B3B62
inline constexpr ui::Color4 kGameBorder{0.490F, 0.431F, 0.294F, 1.0F}; // #7D6E4B
inline constexpr ui::Color4 kGameAccent{0.918F, 0.808F, 0.510F, 1.0F}; // #EACE82
inline constexpr ui::Color4 kGameAccentTint{0.918F, 0.808F, 0.510F, 0.16F};
inline constexpr ui::Color4 kGameTextPrimary{0.965F, 0.953F, 0.910F, 1.0F}; // #F6F3E8
inline constexpr ui::Color4 kGameTextSecondary{0.710F, 0.741F, 0.820F, 1.0F}; // #B5BDD1
inline constexpr ui::Color4 kGameTextMuted{0.451F, 0.490F, 0.588F, 1.0F}; // #737D96

struct UiTheme
{
    bool game_skin = false;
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
    machine::SkinUvRect panel_tile{};
    machine::SkinUvRect cursor{};
    std::array<machine::SkinUvRect, machine::kSkinPsButtonCount> ps_buttons{};

    [[nodiscard]] bool HasSkin() const noexcept
    {
        return game_skin && skin_tex != ui::kInvalidTexture;
    }
};

[[nodiscard]] inline UiTheme MakeNeutralTheme() noexcept
{
    return UiTheme{};
}

[[nodiscard]] UiTheme MakeGameTheme(const ui::SkinAtlas* skin) noexcept;

} // namespace engine::theme
