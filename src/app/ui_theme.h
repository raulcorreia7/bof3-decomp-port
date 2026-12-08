#pragma once

#include <imgui.h>

#include <span>
#include <string>
#include <string_view>

namespace bof3
{

struct UiFonts
{
    ImFont* regular = nullptr;
    ImFont* semibold = nullptr;
    ImFont* title = nullptr;
    ImFont* small = nullptr;
};

inline void PushUiFont(ImFont* font)
{
    if (font != nullptr)
    {
        ImGui::PushFont(font, font->LegacySize);
    }
}

inline void PopUiFont(ImFont* font)
{
    if (font != nullptr)
    {
        ImGui::PopFont();
    }
}

namespace theme
{
inline constexpr ImVec4 kBackdrop{0.055F, 0.078F, 0.125F, 0.86F};
inline constexpr ImVec4 kBackdropOpaque{0.055F, 0.078F, 0.125F, 1.0F};
inline constexpr ImVec4 kRail{0.071F, 0.102F, 0.165F, 0.96F};
inline constexpr ImVec4 kCard{0.086F, 0.122F, 0.188F, 0.96F};
inline constexpr ImVec4 kCardHover{0.118F, 0.165F, 0.251F, 1.0F};
inline constexpr ImVec4 kCardActive{0.149F, 0.208F, 0.322F, 1.0F};
inline constexpr ImVec4 kBorder{0.165F, 0.220F, 0.322F, 0.90F};
inline constexpr ImVec4 kGold{0.851F, 0.655F, 0.290F, 1.0F};
inline constexpr ImVec4 kGoldBright{0.922F, 0.761F, 0.439F, 1.0F};
inline constexpr ImVec4 kGoldDim{0.702F, 0.514F, 0.196F, 1.0F};
inline constexpr ImVec4 kGoldTint{0.851F, 0.655F, 0.290F, 0.18F};
inline constexpr ImVec4 kTextPrimary{0.933F, 0.949F, 0.969F, 1.0F};
inline constexpr ImVec4 kTextSecondary{0.580F, 0.639F, 0.722F, 1.0F};
inline constexpr ImVec4 kTextMuted{0.392F, 0.455F, 0.545F, 1.0F};
inline constexpr ImVec4 kTextOnGold{0.055F, 0.078F, 0.125F, 1.0F};
inline constexpr ImVec4 kSuccess{0.204F, 0.827F, 0.600F, 1.0F};
inline constexpr ImVec4 kWarning{0.961F, 0.620F, 0.043F, 1.0F};
inline constexpr ImVec4 kDanger{0.973F, 0.443F, 0.443F, 1.0F};
inline constexpr ImVec4 kDangerFill{0.550F, 0.150F, 0.180F, 0.85F};
inline constexpr ImVec4 kDangerHover{0.680F, 0.200F, 0.230F, 0.95F};
}

UiFonts LoadUiFonts(ImGuiIO& io);

void ApplyRpgTheme(float dpi_scale);

void DrawBackdropVignette(ImDrawList* draw_list, ImVec2 size, float alpha, bool opaque_launcher);

void DrawGoldDivider(float width = 0.0F);

void DrawSectionHeader(const UiFonts& fonts, const char* title, const char* subtitle = nullptr);

void DrawBadgePill(const char* text, ImVec4 fill, ImVec4 text_col);

[[nodiscard]] bool DrawPrimaryButton(const char* label, ImVec2 size = {0.0F, 0.0F});

[[nodiscard]] bool DrawSecondaryButton(const char* label, ImVec2 size = {0.0F, 0.0F});

[[nodiscard]] bool DrawDangerButton(const char* label, ImVec2 size = {0.0F, 0.0F});

[[nodiscard]] bool DrawToggleRow(const char* label, const char* hint, bool* value);

[[nodiscard]] bool DrawSegmentedRow(const char* label, int* value,
                                    std::span<const char* const> options);

[[nodiscard]] std::string FormatPadSpecWithGlyphs(std::string_view spec);

}
