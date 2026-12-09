#pragma once

#include "engine/ui/backend.h"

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
} // namespace engine::theme
