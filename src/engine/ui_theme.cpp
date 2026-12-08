#include "engine/ui_theme.h"

#include "core/strings.h"
#include "engine/ui_fonts.h"
#include <imgui.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <format>
#include <span>
#include <string>
#include <string_view>

namespace engine
{
namespace
{
constexpr float kRegularFontPx = 17.0F;
constexpr float kTitleFontPx = 26.0F;
constexpr float kSmallFontPx = 14.0F;
constexpr float kPromptGlyphOffsetY = 1.0F;
constexpr float kMinDpiScale = 0.72F;
constexpr float kMaxDpiScale = 3.0F;

constexpr float kRoundingSmall = 4.0F;
constexpr float kRoundingMed = 6.0F;
constexpr float kRoundingLarge = 8.0F;
constexpr float kBorderWidth = 1.0F;
constexpr float kFocusBarWidth = 3.0F;
constexpr float kScrollbarWidth = 8.0F;
constexpr float kGrabMinSize = 12.0F;
constexpr float kPadX = 14.0F;
constexpr float kPadY = 9.0F;
constexpr float kWinPadX = 24.0F;
constexpr float kWinPadY = 18.0F;
constexpr float kItemGapX = 10.0F;
constexpr float kItemGapY = 6.0F;
constexpr float kInnerGapX = 8.0F;
constexpr float kInnerGapY = 6.0F;
constexpr float kDividerHeight = 1.0F;
constexpr float kDividerPadY = 6.0F;
constexpr float kToggleWidth = 42.0F;
constexpr float kToggleHeight = 22.0F;
constexpr float kToggleKnobPad = 3.0F;
constexpr float kHalf = 0.5F;
constexpr float kHeaderSpacingY = 3.0F;
constexpr float kBadgePadX = 9.0F;
constexpr float kBadgePadY = 4.0F;
constexpr float kBadgeRounding = 4.0F;
constexpr float kRowHeight = 42.0F;
constexpr float kRowWithHintHeight = 56.0F;
constexpr float kRowPadX = 14.0F;
constexpr float kRowTopPadY = 8.0F;
constexpr float kRowHintGapY = 2.0F;
constexpr float kDouble = 2.0F;
constexpr float kChoiceLeftZoneW = 220.0F;
constexpr float kChoiceSplitW = 120.0F;
constexpr float kButtonMinHeight = 36.0F;
constexpr int kStyledButtonColors = 4;
constexpr ImVec4 kModalDimColor{0.02F, 0.02F, 0.03F, 0.72F};

ImFont* AddMergedFont(ImGuiIO& io, const char* base_font_b85, float size_px)
{
    ImFontConfig base_cfg;
    ImFont* font =
        io.Fonts->AddFontFromMemoryCompressedBase85TTF(base_font_b85, size_px, &base_cfg);

    ImFontConfig icon_cfg;
    icon_cfg.MergeMode = true;
    icon_cfg.GlyphOffset = ImVec2(0.0F, kPromptGlyphOffsetY);
    static constexpr std::array<ImWchar, 3> kPromptRanges = {
        glyphs::kPromptRangeStart,
        glyphs::kPromptRangeEnd,
        0U,
    };
    io.Fonts->AddFontFromMemoryCompressedBase85TTF(FontPromptIconsBase85(), size_px, &icon_cfg,
                                                   kPromptRanges.data());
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
    c[ImGuiCol_ScrollbarGrabHovered] = theme::kTextMuted;
    c[ImGuiCol_ScrollbarGrabActive] = theme::kAccent;
    c[ImGuiCol_CheckMark] = theme::kAccent;
    c[ImGuiCol_SliderGrab] = theme::kAccent;
    c[ImGuiCol_SliderGrabActive] = theme::kTextPrimary;
    c[ImGuiCol_Button] = theme::kCard;
    c[ImGuiCol_ButtonHovered] = theme::kCardHover;
    c[ImGuiCol_ButtonActive] = theme::kCardActive;
    c[ImGuiCol_Header] = theme::kCardActive;
    c[ImGuiCol_HeaderHovered] = theme::kCardHover;
    c[ImGuiCol_HeaderActive] = theme::kCardActive;
    c[ImGuiCol_Separator] = theme::kBorder;
    c[ImGuiCol_NavCursor] = theme::kAccent;
    c[ImGuiCol_NavWindowingHighlight] = theme::kAccent;
    c[ImGuiCol_ModalWindowDimBg] = kModalDimColor;
}

int s_glyph_style = 0;

const char* FaceOrShoulderLabel(std::string_view lower, int style)
{
    constexpr int kStyleXbox = 2;
    constexpr int kStyleSwitch = 3;
    if (style != kStyleXbox && style != kStyleSwitch)
    {
        return nullptr;
    }

    struct StyleRow
    {
        std::string_view key;
        const char* xbox = nullptr;
        const char* nintendo = nullptr;
    };

    static constexpr std::array<StyleRow, 8> kRows = {{
        {"south", "A", "B"},
        {"east", "B", "A"},
        {"west", "X", "Y"},
        {"north", "Y", "X"},
        {"left_shoulder", "LB", "L"},
        {"right_shoulder", "RB", "R"},
        {"left_trigger", "LT", "ZL"},
        {"right_trigger", "RT", "ZR"},
    }};
    for (const StyleRow& row : kRows)
    {
        if (row.key == lower)
        {
            return (style == kStyleXbox) ? row.xbox : row.nintendo;
        }
    }
    return nullptr;
}

std::string MapSinglePadToken(std::string_view token)
{
    struct Entry
    {
        std::string_view key;
        const char* glyph = nullptr;
        const char* label = nullptr;
    };

    static constexpr std::array<Entry, 25> kMap = {{
        {"south", glyphs::kPsCross, "Cross"},
        {"east", glyphs::kPsCircle, "Circle"},
        {"west", glyphs::kPsSquare, "Square"},
        {"north", glyphs::kPsTriangle, "Triangle"},
        {"dpad_up", glyphs::kDpadUp, "D-Up"},
        {"dpad_down", glyphs::kDpadDown, "D-Down"},
        {"dpad_left", glyphs::kDpadLeft, "D-Left"},
        {"dpad_right", glyphs::kDpadRight, "D-Right"},
        {"left_shoulder", glyphs::kPsL1, "L1"},
        {"right_shoulder", glyphs::kPsR1, "R1"},
        {"left_trigger", glyphs::kPsL2, "L2"},
        {"right_trigger", glyphs::kPsR2, "R2"},
        {"left_stick", glyphs::kPsL3, "L3"},
        {"right_stick", glyphs::kPsR3, "R3"},
        {"start", glyphs::kStart, "Start"},
        {"back", glyphs::kSelect, "Select"},
        {"guide", glyphs::kGuide, "Guide"},
        {"left_stick_up", glyphs::kStickLUp, "L-Up"},
        {"left_stick_down", glyphs::kStickLDown, "L-Down"},
        {"left_stick_left", glyphs::kStickLLeft, "L-Left"},
        {"left_stick_right", glyphs::kStickLRight, "L-Right"},
        {"right_stick_up", glyphs::kStickRUp, "R-Up"},
        {"right_stick_down", glyphs::kStickRDown, "R-Down"},
        {"right_stick_left", glyphs::kStickRLeft, "R-Left"},
        {"right_stick_right", glyphs::kStickRRight, "R-Right"},
    }};
    const std::string lower = core::LowerAscii(core::TrimAscii(token));
    if (const char* over = FaceOrShoulderLabel(lower, s_glyph_style); over != nullptr)
    {
        return over;
    }
    for (const Entry& entry : kMap)
    {
        if (entry.key == lower)
        {
            return std::string(entry.glyph) + " " + entry.label;
        }
    }
    return std::string(core::TrimAscii(token));
}

ImU32 ColorWithAlpha(ImVec4 col, float alpha_scale)
{
    col.w = std::clamp(col.w * alpha_scale, 0.0F, 1.0F);
    return ImGui::ColorConvertFloat4ToU32(col);
}

bool DrawStyledButton(const char* label, ImVec2 size, ImVec4 fill, ImVec4 hover, ImVec4 active,
                      ImVec4 border, const ImVec4* text_col = nullptr)
{
    if (size.y <= 0.0F)
    {
        size.y = kButtonMinHeight;
    }
    ImGui::PushStyleColor(ImGuiCol_Button, fill);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, hover);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, active);
    ImGui::PushStyleColor(ImGuiCol_Border, border);
    int pushed = kStyledButtonColors;
    if (text_col != nullptr)
    {
        ImGui::PushStyleColor(ImGuiCol_Text, *text_col);
        ++pushed;
    }
    const bool clicked = ImGui::Button(label, size);
    ImGui::PopStyleColor(pushed);
    return clicked;
}

ImVec4 RowBackground(bool active, bool hovered, ImVec4 idle_col)
{
    if (active)
    {
        return theme::kCardActive;
    }
    return hovered ? theme::kCardHover : idle_col;
}

void DrawRowFrame(ImDrawList* dl, ImVec2 p0, ImVec2 p1, bool hovered, bool focused, bool active)
{
    const ImVec4 bg = RowBackground(focused || active, hovered, theme::kCard);
    dl->AddRectFilled(p0, p1, ImGui::ColorConvertFloat4ToU32(bg), kRoundingSmall);
    if (focused || active)
    {
        dl->AddRectFilled(p0, ImVec2(p0.x + kFocusBarWidth, p1.y),
                          ImGui::ColorConvertFloat4ToU32(theme::kAccent), kRoundingSmall,
                          ImDrawFlags_RoundCornersLeft);
    }
    dl->AddLine(ImVec2(p0.x, p1.y), p1, ImGui::ColorConvertFloat4ToU32(theme::kBorder),
                kDividerHeight);
}

bool StepKeyLeft()
{
    return ImGui::IsKeyPressed(ImGuiKey_LeftArrow) || ImGui::IsKeyPressed(ImGuiKey_A) ||
           ImGui::IsKeyPressed(ImGuiKey_GamepadDpadLeft);
}

bool StepKeyRight()
{
    return ImGui::IsKeyPressed(ImGuiKey_RightArrow) || ImGui::IsKeyPressed(ImGuiKey_D) ||
           ImGui::IsKeyPressed(ImGuiKey_GamepadDpadRight);
}

bool ConfirmKeyPressed()
{
    return ImGui::IsKeyPressed(ImGuiKey_Enter) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter) ||
           ImGui::IsKeyPressed(ImGuiKey_Space) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceDown);
}

}

float ResponsiveUiScale(ImVec2 display)
{
    constexpr float kRefWidth = 1280.0F;
    constexpr float kRefHeight = 720.0F;
    constexpr float kMinScale = 0.72F;
    constexpr float kMaxScale = 2.40F;
    if (display.x <= 0.0F || display.y <= 0.0F)
    {
        return 1.0F;
    }
    return std::clamp(std::min(display.x / kRefWidth, display.y / kRefHeight), kMinScale,
                      kMaxScale);
}

UiFonts LoadUiFonts(ImGuiIO& io)
{
    io.Fonts->Clear();
    UiFonts fonts{};
    fonts.regular = AddMergedFont(io, FontInterRegularBase85(), kRegularFontPx);
    fonts.semibold = AddMergedFont(io, FontInterSemiBoldBase85(), kRegularFontPx);
    fonts.title = AddMergedFont(io, FontInterSemiBoldBase85(), kTitleFontPx);
    fonts.small = AddMergedFont(io, FontInterRegularBase85(), kSmallFontPx);
    io.FontDefault = fonts.regular;
    return fonts;
}

void ApplyRpgTheme(float dpi_scale)
{
    const float clamped = std::clamp(dpi_scale, kMinDpiScale, kMaxDpiScale);
    ImGuiStyle& style = ImGui::GetStyle();
    style = ImGuiStyle{};

    style.WindowPadding = ImVec2(kWinPadX, kWinPadY);
    style.FramePadding = ImVec2(kPadX, kPadY);
    style.ItemSpacing = ImVec2(kItemGapX, kItemGapY);
    style.ItemInnerSpacing = ImVec2(kInnerGapX, kInnerGapY);
    style.WindowRounding = kRoundingLarge;
    style.ChildRounding = kRoundingMed;
    style.FrameRounding = kRoundingSmall;
    style.PopupRounding = kRoundingMed;
    style.ScrollbarRounding = kRoundingSmall;
    style.GrabRounding = kRoundingSmall;
    style.WindowBorderSize = kBorderWidth;
    style.ChildBorderSize = kBorderWidth;
    style.FrameBorderSize = kBorderWidth;
    style.PopupBorderSize = kBorderWidth;
    style.ScrollbarSize = kScrollbarWidth;
    style.GrabMinSize = kGrabMinSize;

    ApplyPaletteColors(style);
    style.ScaleAllSizes(clamped);
    style.FontScaleMain = clamped;
}

void SyncResponsiveUiScale(ImVec2 display, float dpi_scale, float& applied_scale)
{
    constexpr float kEpsilon = 0.02F;
    const float dpi = dpi_scale > 0.0F ? dpi_scale : 1.0F;
    const float target = std::clamp(ResponsiveUiScale(display) * dpi, kMinDpiScale, kMaxDpiScale);
    if (std::fabs(target - applied_scale) <= kEpsilon)
    {
        return;
    }
    ApplyRpgTheme(target);
    applied_scale = target;
}

void DrawBackdropVignette(ImDrawList* draw_list, ImVec2 size, float alpha, bool opaque_launcher)
{
    const ImVec4 base = opaque_launcher ? theme::kBackdropOpaque : theme::kBackdrop;
    draw_list->AddRectFilled(ImVec2(0.0F, 0.0F), size, ColorWithAlpha(base, alpha));
}

void DrawHairlineDivider(float width)
{
    const float avail = width > 0.0F ? width : ImGui::GetContentRegionAvail().x;
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const float y = pos.y + kDividerPadY;
    ImGui::GetWindowDrawList()->AddLine(ImVec2(pos.x, y), ImVec2(pos.x + avail, y),
                                        ImGui::ColorConvertFloat4ToU32(theme::kBorder),
                                        kDividerHeight);
    ImGui::Dummy(ImVec2(avail, (kDividerPadY * kDouble) + kDividerHeight));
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
    DrawHairlineDivider();
}

void DrawBadgePill(const char* text, ImVec4 fill, ImVec4 text_col)
{
    const ImVec2 txt_size = ImGui::CalcTextSize(text);
    const ImVec2 box(txt_size.x + (kBadgePadX * 2.0F), txt_size.y + (kBadgePadY * 2.0F));
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(pos, ImVec2(pos.x + box.x, pos.y + box.y),
                      ImGui::ColorConvertFloat4ToU32(fill), kBadgeRounding);
    dl->AddRect(pos, ImVec2(pos.x + box.x, pos.y + box.y),
                ImGui::ColorConvertFloat4ToU32(theme::kBorder), kBadgeRounding, kBorderWidth);
    dl->AddText(ImVec2(pos.x + kBadgePadX, pos.y + kBadgePadY),
                ImGui::ColorConvertFloat4ToU32(text_col), text);
    ImGui::Dummy(box);
}

bool DrawRailItem(const char* label, bool active, float height)
{
    ImGui::PushID(label);
    const float w = ImGui::GetContentRegionAvail().x;
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const bool clicked =
        ImGui::InvisibleButton("##rail_btn", ImVec2(w, height), ImGuiButtonFlags_EnableNav);
    const bool hovered = ImGui::IsItemHovered();
    const bool focused = ImGui::IsItemFocused();
    const bool hit = clicked || (focused && ConfirmKeyPressed());

    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 p1(pos.x + w, pos.y + height);
    const ImVec4 bg = RowBackground(active, hovered || focused, theme::kRail);
    dl->AddRectFilled(pos, p1, ImGui::ColorConvertFloat4ToU32(bg), kRoundingSmall);
    if (active || focused)
    {
        dl->AddRectFilled(pos, ImVec2(pos.x + kFocusBarWidth, p1.y),
                          ImGui::ColorConvertFloat4ToU32(theme::kAccent), kRoundingSmall,
                          ImDrawFlags_RoundCornersLeft);
    }
    const ImVec2 txt_size = ImGui::CalcTextSize(label);
    const ImVec4 txt_col =
        (active || focused || hovered) ? theme::kTextPrimary : theme::kTextSecondary;
    dl->AddText(ImVec2(pos.x + kRowPadX, pos.y + ((height - txt_size.y) * kHalf)),
                ImGui::ColorConvertFloat4ToU32(txt_col), label);
    ImGui::PopID();
    return hit;
}

bool DrawPrimaryButton(const char* label, ImVec2 size)
{
    return DrawStyledButton(label, size, theme::kCardActive, theme::kCardHover, theme::kCardActive,
                            theme::kAccent, &theme::kTextPrimary);
}

bool DrawSecondaryButton(const char* label, ImVec2 size)
{
    return DrawStyledButton(label, size, theme::kCard, theme::kCardHover, theme::kCardActive,
                            theme::kBorder, &theme::kTextPrimary);
}

bool DrawDangerButton(const char* label, ImVec2 size)
{
    return DrawStyledButton(label, size, theme::kDangerFill, theme::kDangerHover, theme::kDanger,
                            theme::kDanger, &theme::kTextPrimary);
}

namespace
{
void DrawTogglePill(ImDrawList* dl, ImVec2 p1, float top_y, float h, bool value, bool focused)
{
    const ImVec2 pill_pos(p1.x - kRowPadX - kToggleWidth, top_y + ((h - kToggleHeight) * kHalf));
    const float radius = kToggleHeight * kHalf;
    const ImVec4 track_col = value ? theme::kAccent : theme::kCardHover;
    const ImVec4 knob_col = value ? theme::kBackdropOpaque : theme::kTextSecondary;
    dl->AddRectFilled(pill_pos, ImVec2(pill_pos.x + kToggleWidth, pill_pos.y + kToggleHeight),
                      ImGui::ColorConvertFloat4ToU32(track_col), radius);
    dl->AddRect(pill_pos, ImVec2(pill_pos.x + kToggleWidth, pill_pos.y + kToggleHeight),
                ImGui::ColorConvertFloat4ToU32(focused ? theme::kAccent : theme::kBorder), radius,
                kBorderWidth);
    const float knob_x = value ? (pill_pos.x + kToggleWidth - radius) : (pill_pos.x + radius);
    dl->AddCircleFilled(ImVec2(knob_x, pill_pos.y + radius), radius - kToggleKnobPad,
                        ImGui::ColorConvertFloat4ToU32(knob_col));
}

int ComputeChoiceDelta(bool focused, bool clicked, ImVec2 pos, float w)
{
    if (focused && StepKeyLeft())
    {
        return -1;
    }
    if (focused && (StepKeyRight() || ConfirmKeyPressed()))
    {
        return 1;
    }
    if (!clicked)
    {
        return 0;
    }
    const float mouse_x = ImGui::GetIO().MousePos.x;
    const float left_edge = pos.x + w - kChoiceLeftZoneW;
    const float split_x = pos.x + w - kChoiceSplitW;
    return (mouse_x >= left_edge && mouse_x < split_x) ? -1 : 1;
}
}

bool DrawToggleRow(const char* label, const char* hint, bool* value)
{
    ImGui::PushID(label);
    const bool has_hint = (hint != nullptr && hint[0] != '\0');
    const float w = ImGui::GetContentRegionAvail().x;
    const float h = has_hint ? kRowWithHintHeight : kRowHeight;
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const bool clicked =
        ImGui::InvisibleButton("##toggle_row", ImVec2(w, h), ImGuiButtonFlags_EnableNav);
    const bool hovered = ImGui::IsItemHovered();
    const bool focused = ImGui::IsItemFocused();
    if (focused)
    {
        ImGui::SetItemKeyOwner(ImGuiKey_LeftArrow);
        ImGui::SetItemKeyOwner(ImGuiKey_RightArrow);
        ImGui::SetItemKeyOwner(ImGuiKey_GamepadDpadLeft);
        ImGui::SetItemKeyOwner(ImGuiKey_GamepadDpadRight);
    }
    const bool toggled =
        clicked || (focused && (ConfirmKeyPressed() || StepKeyLeft() || StepKeyRight()));
    if (toggled)
    {
        *value = !*value;
    }

    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 p1(pos.x + w, pos.y + h);
    DrawRowFrame(dl, pos, p1, hovered, focused, false);

    const float text_x = pos.x + kRowPadX;
    const ImVec2 lbl_sz = ImGui::CalcTextSize(label);
    if (has_hint)
    {
        const float top_y = pos.y + kRowTopPadY;
        dl->AddText(ImVec2(text_x, top_y), ImGui::ColorConvertFloat4ToU32(theme::kTextPrimary),
                    label);
        dl->AddText(ImVec2(text_x, top_y + lbl_sz.y + kRowHintGapY),
                    ImGui::ColorConvertFloat4ToU32(theme::kTextSecondary), hint);
    }
    else
    {
        dl->AddText(ImVec2(text_x, pos.y + ((h - lbl_sz.y) * kHalf)),
                    ImGui::ColorConvertFloat4ToU32(theme::kTextPrimary), label);
    }
    DrawTogglePill(dl, p1, pos.y, h, *value, focused);
    ImGui::PopID();
    return toggled;
}

bool DrawChoiceRow(const char* label, int* value, std::span<const char* const> options)
{
    if (options.empty())
    {
        return false;
    }
    ImGui::PushID(label);
    const int count = static_cast<int>(options.size());
    *value = std::clamp(*value, 0, count - 1);

    const float w = ImGui::GetContentRegionAvail().x;
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const bool clicked =
        ImGui::InvisibleButton("##choice_row", ImVec2(w, kRowHeight), ImGuiButtonFlags_EnableNav);
    const bool hovered = ImGui::IsItemHovered();
    const bool focused = ImGui::IsItemFocused();
    if (focused)
    {
        ImGui::SetItemKeyOwner(ImGuiKey_LeftArrow);
        ImGui::SetItemKeyOwner(ImGuiKey_RightArrow);
        ImGui::SetItemKeyOwner(ImGuiKey_GamepadDpadLeft);
        ImGui::SetItemKeyOwner(ImGuiKey_GamepadDpadRight);
    }

    const int delta = ComputeChoiceDelta(focused, clicked, pos, w);
    if (delta != 0)
    {
        *value = (*value + delta + count) % count;
    }

    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 p1(pos.x + w, pos.y + kRowHeight);
    DrawRowFrame(dl, pos, p1, hovered, focused, false);

    const ImVec2 lbl_sz = ImGui::CalcTextSize(label);
    dl->AddText(ImVec2(pos.x + kRowPadX, pos.y + ((kRowHeight - lbl_sz.y) * kHalf)),
                ImGui::ColorConvertFloat4ToU32(theme::kTextPrimary), label);

    const std::string val_text = std::format("<  {}  >", options[static_cast<std::size_t>(*value)]);
    const ImVec2 val_sz = ImGui::CalcTextSize(val_text.c_str());
    const ImVec4 val_col = (focused || hovered) ? theme::kTextPrimary : theme::kTextSecondary;
    dl->AddText(ImVec2(p1.x - kRowPadX - val_sz.x, pos.y + ((kRowHeight - val_sz.y) * kHalf)),
                ImGui::ColorConvertFloat4ToU32(val_col), val_text.c_str());
    ImGui::PopID();
    return delta != 0;
}

void DrawPromptBar(const UiFonts& fonts, std::span<const PromptHint> hints)
{
    constexpr float kKeyPadX = 8.0F;
    constexpr float kKeyPadY = 2.0F;
    constexpr float kKeyLabelGap = 6.0F;
    constexpr float kHintGap = 18.0F;
    constexpr float kKeyRounding = 5.0F;

    const ImVec2 display = ImGui::GetIO().DisplaySize;
    const ImVec2 p0(0.0F, display.y - kFooterBarHeight);
    const ImVec2 p1(display.x, display.y);
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    dl->AddRectFilled(p0, p1, ImGui::ColorConvertFloat4ToU32(theme::kRail));
    dl->AddLine(p0, ImVec2(display.x, p0.y), ImGui::ColorConvertFloat4ToU32(theme::kBorder),
                kDividerHeight);
    PushUiFont(fonts.small);
    float x = kWinPadX;
    const float mid_y = p0.y + (kFooterBarHeight * kHalf);
    for (const PromptHint& hint : hints)
    {
        const ImVec2 key_sz =
            ImGui::CalcTextSize(hint.key.data(), hint.key.data() + hint.key.size());
        const ImVec2 lbl_sz =
            ImGui::CalcTextSize(hint.label.data(), hint.label.data() + hint.label.size());
        const float pill_w = key_sz.x + (kKeyPadX * 2.0F);
        const float pill_h = key_sz.y + (kKeyPadY * 2.0F);
        if (x + pill_w + kKeyLabelGap + lbl_sz.x + kWinPadX > display.x)
        {
            break;
        }
        const ImVec2 kp0(x, mid_y - (pill_h * kHalf));
        const ImVec2 kp1(x + pill_w, kp0.y + pill_h);
        dl->AddRectFilled(kp0, kp1, ImGui::ColorConvertFloat4ToU32(theme::kCard), kKeyRounding);
        dl->AddRect(kp0, kp1, ImGui::ColorConvertFloat4ToU32(theme::kBorder), kKeyRounding);
        dl->AddText(ImVec2(kp0.x + kKeyPadX, kp0.y + kKeyPadY),
                    ImGui::ColorConvertFloat4ToU32(theme::kTextPrimary), hint.key.data(),
                    hint.key.data() + hint.key.size());
        x = kp1.x + kKeyLabelGap;
        dl->AddText(ImVec2(x, mid_y - (lbl_sz.y * kHalf)),
                    ImGui::ColorConvertFloat4ToU32(theme::kTextSecondary), hint.label.data(),
                    hint.label.data() + hint.label.size());
        x += lbl_sz.x + kHintGap;
    }
    PopUiFont(fonts.small);
}

void DrawFooterBar(const UiFonts& fonts, std::string_view text)
{
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    const ImVec2 p0(0.0F, display.y - kFooterBarHeight);
    const ImVec2 p1(display.x, display.y);
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    dl->AddRectFilled(p0, p1, ImGui::ColorConvertFloat4ToU32(theme::kRail));
    dl->AddLine(p0, ImVec2(display.x, p0.y), ImGui::ColorConvertFloat4ToU32(theme::kBorder),
                kDividerHeight);
    PushUiFont(fonts.small);
    const std::string buf(text);
    const ImVec2 sz = ImGui::CalcTextSize(buf.c_str());
    dl->AddText(ImVec2(kWinPadX, p0.y + ((kFooterBarHeight - sz.y) * kHalf)),
                ImGui::ColorConvertFloat4ToU32(theme::kTextSecondary), buf.c_str());
    PopUiFont(fonts.small);
}

void SetGlyphStyleOverride(int style) noexcept
{
    constexpr int kMaxGlyphStyle = 3;
    s_glyph_style = std::clamp(style, 0, kMaxGlyphStyle);
}

std::string FormatPadSpecWithGlyphs(std::string_view spec)
{
    const auto parts = core::SplitTrimmed(spec, '+', false);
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
