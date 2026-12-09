#pragma once

#include <imgui.h>

#include <span>
#include <string>
#include <string_view>

namespace engine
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
inline constexpr ImVec4 kBackdrop{0.055F, 0.063F, 0.075F, 0.86F}; // #0E1013
inline constexpr ImVec4 kBackdropOpaque{0.055F, 0.063F, 0.075F, 1.0F}; // #0E1013
inline constexpr ImVec4 kRail{0.078F, 0.086F, 0.102F, 0.98F}; // #14161A
inline constexpr ImVec4 kCard{0.102F, 0.114F, 0.133F, 0.98F}; // #1A1D22
inline constexpr ImVec4 kCardHover{0.133F, 0.149F, 0.176F, 1.0F}; // #22262D
inline constexpr ImVec4 kCardActive{0.165F, 0.184F, 0.220F, 1.0F}; // #2A2F38
inline constexpr ImVec4 kBorder{0.173F, 0.188F, 0.224F, 1.0F}; // #2C3039
inline constexpr ImVec4 kAccent{0.784F, 0.737F, 0.659F, 1.0F}; // #C8BCA8
inline constexpr ImVec4 kAccentTint{0.784F, 0.737F, 0.659F, 0.12F}; // #C8BCA8 @ 12%
inline constexpr ImVec4 kTextPrimary{0.918F, 0.925F, 0.937F, 1.0F}; // #EAECEF
inline constexpr ImVec4 kTextSecondary{0.580F, 0.604F, 0.651F, 1.0F}; // #949AA6
inline constexpr ImVec4 kTextMuted{0.420F, 0.447F, 0.498F, 1.0F}; // #6B727F
inline constexpr ImVec4 kDanger{0.722F, 0.353F, 0.353F, 1.0F}; // #B85A5A
inline constexpr ImVec4 kDangerFill{0.275F, 0.133F, 0.141F, 0.92F}; // #462224
inline constexpr ImVec4 kDangerHover{0.369F, 0.173F, 0.184F, 1.0F}; // #5E2C2F
}

inline constexpr float kFooterBarHeight = 40.0F;
inline constexpr float kCompactLayoutWidth = 820.0F;

[[nodiscard]] float ResponsiveUiScale(ImVec2 display);

UiFonts LoadUiFonts(ImGuiIO& io);

void ApplyRpgTheme(float dpi_scale);

void SyncResponsiveUiScale(ImVec2 display, float dpi_scale, float& applied_scale);

void DrawBackdropVignette(ImDrawList* draw_list, ImVec2 size, float alpha, bool opaque_launcher);

void DrawHairlineDivider(float width = 0.0F);

void DrawSectionHeader(const UiFonts& fonts, const char* title, const char* subtitle = nullptr);

void DrawBadgePill(const char* text, ImVec4 fill, ImVec4 text_col);

[[nodiscard]] bool DrawRailItem(const char* label, bool active, float height);

[[nodiscard]] bool DrawPrimaryButton(const char* label, ImVec2 size = {0.0F, 0.0F});

[[nodiscard]] bool DrawSecondaryButton(const char* label, ImVec2 size = {0.0F, 0.0F});

[[nodiscard]] bool DrawDangerButton(const char* label, ImVec2 size = {0.0F, 0.0F});

[[nodiscard]] bool DrawToggleRow(const char* label, const char* hint, bool* value);

[[nodiscard]] bool DrawChoiceRow(const char* label, int* value,
                                 std::span<const char* const> options);

struct PromptHint
{
    std::string_view key;
    std::string_view label;
};

void DrawFooterBar(const UiFonts& fonts, std::string_view text);
void DrawPromptBar(const UiFonts& fonts, std::span<const PromptHint> hints);

void SetGlyphStyleOverride(int style) noexcept;

[[nodiscard]] std::string FormatPadSpecWithGlyphs(std::string_view spec);

}
