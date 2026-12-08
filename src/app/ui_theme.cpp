#include "app/ui_theme.h"

#include "app/ui_fonts.h"
#include "base/strings.h"

#include <imgui.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace bof3
{
namespace
{
constexpr float kRegularFontPx = 17.0F;
constexpr float kTitleFontPx = 28.0F;
constexpr float kSmallFontPx = 14.0F;
constexpr float kPromptGlyphOffsetY = 1.0F;
constexpr float kMinDpiScale = 1.0F;
constexpr float kMaxDpiScale = 3.0F;

constexpr float kRoundingSmall = 6.0F;
constexpr float kRoundingMed = 8.0F;
constexpr float kRoundingLarge = 12.0F;
constexpr float kBorderWidth = 1.0F;
constexpr float kScrollbarWidth = 10.0F;
constexpr float kGrabMinSize = 12.0F;
constexpr float kPadX = 14.0F;
constexpr float kPadY = 9.0F;
constexpr float kWinPadX = 24.0F;
constexpr float kWinPadY = 20.0F;
constexpr float kItemGapX = 12.0F;
constexpr float kItemGapY = 10.0F;
constexpr float kInnerGapX = 8.0F;
constexpr float kInnerGapY = 6.0F;
constexpr float kDividerHeight = 1.5F;
constexpr float kDividerPadY = 6.0F;
constexpr float kToggleWidth = 46.0F;
constexpr float kToggleHeight = 24.0F;
constexpr float kToggleKnobPad = 3.0F;
constexpr float kHalf = 0.5F;
constexpr float kGlowTopAlpha = 0.14F;
constexpr float kVignetteEdgeAlpha = 0.42F;
constexpr float kVignetteRadiusFactor = 0.72F;
constexpr float kHeaderSpacingY = 4.0F;
constexpr float kBadgePadX = 9.0F;
constexpr float kBadgePadY = 4.0F;
constexpr float kBadgeRounding = 6.0F;
constexpr float kChoiceMinWidth = 220.0F;
constexpr float kChoiceRightFrac = 0.48F;
constexpr float kButtonMinHeight = 36.0F;
constexpr float kRowControlGap = 8.0F;
constexpr float kDouble = 2.0F;
constexpr int kPrimaryStyleColors = 5;
constexpr int kSecondaryStyleColors = 4;
constexpr int kDangerStyleColors = 4;
constexpr ImVec4 kModalDimColor{0.02F, 0.03F, 0.06F, 0.72F};

ImFont* AddMergedFont(ImGuiIO& io, const CompressedFontData& base_font, float size_px)
{
    ImFontConfig base_cfg;
    base_cfg.FontDataOwnedByAtlas = false;
    ImFont* font = io.Fonts->AddFontFromMemoryCompressedTTF(
        base_font.words.data(), static_cast<int>(base_font.compressed_size), size_px, &base_cfg);

    const CompressedFontData icons = FontPromptIcons();
    ImFontConfig icon_cfg;
    icon_cfg.FontDataOwnedByAtlas = false;
    icon_cfg.MergeMode = true;
    icon_cfg.GlyphOffset = ImVec2(0.0F, kPromptGlyphOffsetY);
    static constexpr std::array<ImWchar, 3> kPromptRanges = {
        glyphs::kPromptRangeStart,
        glyphs::kPromptRangeEnd,
        0U,
    };
    io.Fonts->AddFontFromMemoryCompressedTTF(icons.words.data(),
                                             static_cast<int>(icons.compressed_size), size_px,
                                             &icon_cfg, kPromptRanges.data());
    return font;
}

void ApplyPaletteColors(ImGuiStyle& style)
{
    ImVec4* c = style.Colors;
    c[ImGuiCol_Text] = theme::kTextPrimary;
    c[ImGuiCol_TextDisabled] = theme::kTextMuted;
    c[ImGuiCol_WindowBg] = theme::kBackdrop;
    c[ImGuiCol_ChildBg] = theme::kCard;
    c[ImGuiCol_PopupBg] = theme::kRail;
    c[ImGuiCol_Border] = theme::kBorder;
    c[ImGuiCol_BorderShadow] = ImVec4(0.0F, 0.0F, 0.0F, 0.0F);
    c[ImGuiCol_FrameBg] = theme::kCard;
    c[ImGuiCol_FrameBgHovered] = theme::kCardHover;
    c[ImGuiCol_FrameBgActive] = theme::kCardActive;
    c[ImGuiCol_TitleBg] = theme::kRail;
    c[ImGuiCol_TitleBgActive] = theme::kRail;
    c[ImGuiCol_ScrollbarBg] = ImVec4(0.0F, 0.0F, 0.0F, 0.0F);
    c[ImGuiCol_ScrollbarGrab] = theme::kBorder;
    c[ImGuiCol_ScrollbarGrabHovered] = theme::kGoldDim;
    c[ImGuiCol_ScrollbarGrabActive] = theme::kGold;
    c[ImGuiCol_CheckMark] = theme::kGold;
    c[ImGuiCol_SliderGrab] = theme::kGold;
    c[ImGuiCol_SliderGrabActive] = theme::kGoldBright;
    c[ImGuiCol_Button] = theme::kCard;
    c[ImGuiCol_ButtonHovered] = theme::kCardHover;
    c[ImGuiCol_ButtonActive] = theme::kCardActive;
    c[ImGuiCol_Header] = theme::kGoldTint;
    c[ImGuiCol_HeaderHovered] = theme::kCardHover;
    c[ImGuiCol_HeaderActive] = theme::kCardActive;
    c[ImGuiCol_Separator] = theme::kBorder;
    c[ImGuiCol_NavCursor] = theme::kGold;
    c[ImGuiCol_NavWindowingHighlight] = theme::kGoldBright;
    c[ImGuiCol_ModalWindowDimBg] = kModalDimColor;
}

std::string MapSinglePadToken(std::string_view token)
{
    struct Entry
    {
        std::string_view key;
        const char* display = nullptr;
    };

    static constexpr std::array<Entry, 25> kMap = {{
        {"south", "\xE2\x87\xA3 Cross"},
        {"east", "\xE2\x87\xA2 Circle"},
        {"west", "\xE2\x87\xA0 Square"},
        {"north", "\xE2\x87\xA1 Triangle"},
        {"dpad_up", "\xE2\x86\x9F D-Up"},
        {"dpad_down", "\xE2\x86\xA1 D-Down"},
        {"dpad_left", "\xE2\x86\x9E D-Left"},
        {"dpad_right", "\xE2\x86\xA0 D-Right"},
        {"left_shoulder", "\xE2\x86\xB0 L1"},
        {"right_shoulder", "\xE2\x86\xB1 R1"},
        {"left_trigger", "\xE2\x86\xB2 L2"},
        {"right_trigger", "\xE2\x86\xB3 R2"},
        {"left_stick", "\xE2\x86\xBA L3"},
        {"right_stick", "\xE2\x86\xBB R3"},
        {"start", "\xE2\x87\xB8 Start"},
        {"back", "\xE2\x87\xB7 Select"},
        {"guide", "\xE2\x87\xB9 Guide"},
        {"left_stick_up", "\xE2\x86\xBE L-Up"},
        {"left_stick_down", "\xE2\x87\x82 L-Down"},
        {"left_stick_left", "\xE2\x86\xBC L-Left"},
        {"left_stick_right", "\xE2\x87\x80 L-Right"},
        {"right_stick_up", "\xE2\x86\xBF R-Up"},
        {"right_stick_down", "\xE2\x87\x83 R-Down"},
        {"right_stick_left", "\xE2\x86\xBD R-Left"},
        {"right_stick_right", "\xE2\x87\x81 R-Right"},
    }};
    const std::string lower = LowerAscii(TrimAscii(token));
    for (const Entry& entry : kMap)
    {
        if (entry.key == lower)
        {
            return entry.display;
        }
    }
    return std::string(TrimAscii(token));
}

ImU32 ColorWithAlpha(ImVec4 col, float alpha_scale)
{
    col.w = std::clamp(col.w * alpha_scale, 0.0F, 1.0F);
    return ImGui::ColorConvertFloat4ToU32(col);
}

}

UiFonts LoadUiFonts(ImGuiIO& io)
{
    io.Fonts->Clear();
    UiFonts fonts{};
    fonts.regular = AddMergedFont(io, FontInterRegular(), kRegularFontPx);
    fonts.semibold = AddMergedFont(io, FontInterSemiBold(), kRegularFontPx);
    fonts.title = AddMergedFont(io, FontInterSemiBold(), kTitleFontPx);
    fonts.small = AddMergedFont(io, FontInterRegular(), kSmallFontPx);
    io.FontDefault = fonts.regular;
    return fonts;
}

void ApplyRpgTheme(float dpi_scale)
{
    const float clamped = std::clamp(dpi_scale, kMinDpiScale, kMaxDpiScale);
    ImGuiStyle& style = ImGui::GetStyle();
    style = ImGuiStyle{};
    ApplyPaletteColors(style);

    style.WindowRounding = 0.0F;
    style.ChildRounding = kRoundingLarge;
    style.FrameRounding = kRoundingMed;
    style.GrabRounding = kRoundingMed;
    style.PopupRounding = kRoundingLarge;
    style.ScrollbarRounding = kRoundingSmall;
    style.WindowBorderSize = 0.0F;
    style.ChildBorderSize = kBorderWidth;
    style.FrameBorderSize = kBorderWidth;
    style.PopupBorderSize = kBorderWidth;
    style.WindowPadding = ImVec2(kWinPadX, kWinPadY);
    style.FramePadding = ImVec2(kPadX, kPadY);
    style.ItemSpacing = ImVec2(kItemGapX, kItemGapY);
    style.ItemInnerSpacing = ImVec2(kInnerGapX, kInnerGapY);
    style.ScrollbarSize = kScrollbarWidth;
    style.GrabMinSize = kGrabMinSize;

    style.ScaleAllSizes(clamped);
    style.FontScaleDpi = clamped;
}

void DrawBackdropVignette(ImDrawList* draw_list, ImVec2 size, float alpha, bool opaque_launcher)
{
    if (draw_list == nullptr || alpha <= 0.0F)
    {
        return;
    }
    const ImVec4 top = opaque_launcher ? ImVec4(0.075F, 0.106F, 0.168F, 1.0F) : theme::kBackdrop;
    const ImVec4 bot = opaque_launcher ? ImVec4(0.039F, 0.055F, 0.094F, 1.0F)
                                       : ImVec4(0.031F, 0.043F, 0.078F, 0.92F);
    const ImU32 c_top = ColorWithAlpha(top, alpha);
    const ImU32 c_bot = ColorWithAlpha(bot, alpha);
    draw_list->AddRectFilledMultiColor(ImVec2(0.0F, 0.0F), size, c_top, c_top, c_bot, c_bot);

    // Subtle warm-gold crown highlight along the top center.
    const float glow_h = size.y * kVignetteRadiusFactor;
    const ImU32 gold_glow = ColorWithAlpha(
        ImVec4(theme::kGold.x, theme::kGold.y, theme::kGold.z, kGlowTopAlpha), alpha);
    const ImU32 zero = ColorWithAlpha(ImVec4(0.0F, 0.0F, 0.0F, 0.0F), alpha);
    draw_list->AddRectFilledMultiColor(ImVec2(0.0F, 0.0F), ImVec2(size.x, glow_h * kHalf),
                                       gold_glow, gold_glow, zero, zero);

    const ImU32 edge = ColorWithAlpha(ImVec4(0.01F, 0.02F, 0.04F, kVignetteEdgeAlpha), alpha);
    draw_list->AddRectFilledMultiColor(ImVec2(0.0F, size.y * kHalf), size, zero, zero, edge, edge);
}

void DrawGoldDivider(float width)
{
    const float span = width > 0.0F ? width : ImGui::GetContentRegionAvail().x;
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float y = pos.y + kDividerPadY;
    const ImU32 gold = ImGui::ColorConvertFloat4ToU32(theme::kGold);
    const ImU32 fade = ImGui::ColorConvertFloat4ToU32(
        ImVec4(theme::kGold.x, theme::kGold.y, theme::kGold.z, 0.0F));
    dl->AddRectFilledMultiColor(ImVec2(pos.x, y),
                                ImVec2(pos.x + (span * kHalf), y + kDividerHeight), gold, gold,
                                gold, gold);
    dl->AddRectFilledMultiColor(ImVec2(pos.x + (span * kHalf), y),
                                ImVec2(pos.x + span, y + kDividerHeight), gold, fade, fade, gold);
    ImGui::Dummy(ImVec2(span, (kDividerPadY * kDouble) + kDividerHeight));
}

void DrawSectionHeader(const UiFonts& fonts, const char* title, const char* subtitle)
{
    PushUiFont(fonts.title);
    ImGui::TextColored(theme::kTextPrimary, "%s", title);
    PopUiFont(fonts.title);
    if (subtitle != nullptr && subtitle[0] != '\0')
    {
        ImGui::Dummy(ImVec2(0.0F, kHeaderSpacingY));
        ImGui::TextColored(theme::kTextSecondary, "%s", subtitle);
    }
    DrawGoldDivider();
}

void DrawBadgePill(const char* text, ImVec4 fill, ImVec4 text_col)
{
    const ImVec2 txt_size = ImGui::CalcTextSize(text);
    const ImVec2 box(txt_size.x + (kBadgePadX * kDouble), txt_size.y + (kBadgePadY * kDouble));
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(pos, ImVec2(pos.x + box.x, pos.y + box.y),
                      ImGui::ColorConvertFloat4ToU32(fill), kBadgeRounding);
    dl->AddText(ImVec2(pos.x + kBadgePadX, pos.y + kBadgePadY),
                ImGui::ColorConvertFloat4ToU32(text_col), text);
    ImGui::Dummy(box);
}

bool DrawPrimaryButton(const char* label, ImVec2 size)
{
    if (size.y <= 0.0F)
    {
        size.y = kButtonMinHeight;
    }
    ImGui::PushStyleColor(ImGuiCol_Button, theme::kGold);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, theme::kGoldBright);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, theme::kGoldDim);
    ImGui::PushStyleColor(ImGuiCol_Text, theme::kTextOnGold);
    ImGui::PushStyleColor(ImGuiCol_Border, theme::kGoldBright);
    const bool clicked = ImGui::Button(label, size);
    ImGui::PopStyleColor(kPrimaryStyleColors);
    return clicked;
}

bool DrawSecondaryButton(const char* label, ImVec2 size)
{
    if (size.y <= 0.0F)
    {
        size.y = kButtonMinHeight;
    }
    ImGui::PushStyleColor(ImGuiCol_Button, theme::kCard);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, theme::kCardHover);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, theme::kCardActive);
    ImGui::PushStyleColor(ImGuiCol_Border, theme::kBorder);
    const bool clicked = ImGui::Button(label, size);
    ImGui::PopStyleColor(kSecondaryStyleColors);
    return clicked;
}

bool DrawDangerButton(const char* label, ImVec2 size)
{
    if (size.y <= 0.0F)
    {
        size.y = kButtonMinHeight;
    }
    ImGui::PushStyleColor(ImGuiCol_Button, theme::kDangerFill);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, theme::kDangerHover);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, theme::kDanger);
    ImGui::PushStyleColor(ImGuiCol_Border, theme::kDanger);
    const bool clicked = ImGui::Button(label, size);
    ImGui::PopStyleColor(kDangerStyleColors);
    return clicked;
}

bool DrawToggleRow(const char* label, const char* hint, bool* value)
{
    ImGui::PushID(label);
    const float full_w = ImGui::GetContentRegionAvail().x;
    ImGui::BeginGroup();
    ImGui::TextColored(theme::kTextPrimary, "%s", label);
    if (hint != nullptr && hint[0] != '\0')
    {
        ImGui::TextColored(theme::kTextSecondary, "%s", hint);
    }
    ImGui::EndGroup();

    const float pill_x =
        std::max(ImGui::GetCursorPosX() + full_w - kToggleWidth,
                 ImGui::GetItemRectMax().x - ImGui::GetWindowPos().x + kRowControlGap);
    ImGui::SameLine();
    ImGui::SetCursorPosX(pill_x);
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const bool clicked = ImGui::InvisibleButton("##toggle", ImVec2(kToggleWidth, kToggleHeight));
    if (clicked)
    {
        *value = !*value;
    }
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float radius = kToggleHeight * kHalf;
    const ImVec4 track_col = *value ? theme::kGold : theme::kCardActive;
    const ImVec4 border_col =
        ImGui::IsItemHovered() || ImGui::IsItemFocused() ? theme::kGoldBright : theme::kBorder;
    dl->AddRectFilled(pos, ImVec2(pos.x + kToggleWidth, pos.y + kToggleHeight),
                      ImGui::ColorConvertFloat4ToU32(track_col), radius);
    dl->AddRect(pos, ImVec2(pos.x + kToggleWidth, pos.y + kToggleHeight),
                ImGui::ColorConvertFloat4ToU32(border_col), radius, kBorderWidth);
    const float knob_x = *value ? (pos.x + kToggleWidth - radius) : (pos.x + radius);
    dl->AddCircleFilled(ImVec2(knob_x, pos.y + radius), radius - kToggleKnobPad,
                        ImGui::ColorConvertFloat4ToU32(theme::kTextPrimary));
    ImGui::PopID();
    return clicked;
}

bool DrawSegmentedRow(const char* label, int* value, std::span<const char* const> options)
{
    if (options.empty())
    {
        return false;
    }
    ImGui::PushID(label);
    const float avail_w = ImGui::GetContentRegionAvail().x;
    const float group_w = std::max(kChoiceMinWidth, avail_w * kChoiceRightFrac);
    const float btn_w = (group_w - (static_cast<float>(options.size() - 1U) * kInnerGapX)) /
                        static_cast<float>(options.size());

    ImGui::AlignTextToFramePadding();
    ImGui::TextColored(theme::kTextPrimary, "%s", label);
    ImGui::SameLine();
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() +
                         std::max(0.0F, ImGui::GetContentRegionAvail().x - group_w));

    bool changed = false;
    for (std::size_t i = 0; i < options.size(); ++i)
    {
        if (i > 0U)
        {
            ImGui::SameLine(0.0F, kInnerGapX);
        }
        const bool selected = std::cmp_equal(*value, i);
        const bool hit = selected ? DrawPrimaryButton(options[i], ImVec2(btn_w, 0.0F))
                                  : DrawSecondaryButton(options[i], ImVec2(btn_w, 0.0F));
        if (hit && !selected)
        {
            *value = static_cast<int>(i);
            changed = true;
        }
    }
    ImGui::PopID();
    return changed;
}

std::string FormatPadSpecWithGlyphs(std::string_view spec)
{
    const auto parts = SplitTrimmed(spec, '+', false);
    if (parts.empty())
    {
        return {};
    }
    std::string out;
    for (std::size_t i = 0; i < parts.size(); ++i)
    {
        if (i > 0U)
        {
            out += " + ";
        }
        out += MapSinglePadToken(parts[i]);
    }
    return out;
}

}
