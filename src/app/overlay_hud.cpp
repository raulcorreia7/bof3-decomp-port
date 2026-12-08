#include "app/overlay_views.h"
#include "app/ui_theme.h"

#include <imgui.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <format>
#include <numbers>
#include <span>
#include <string>

namespace bof3
{
namespace
{
constexpr int kRadialCount = 8;
constexpr float kTwoPi = 2.0F * std::numbers::pi_v<float>;
constexpr float kHalfPi = 0.5F * std::numbers::pi_v<float>;
constexpr float kHalf = 0.5F;
constexpr float kRadialInnerR = 72.0F;
constexpr float kRadialOuterR = 200.0F;
constexpr float kRadialLabelR = 138.0F;
constexpr float kRadialStickDeadzone = 0.35F;
constexpr float kRadialMouseDeadzone = 36.0F;
constexpr float kRadialRingBorder = 2.0F;
constexpr float kRadialArcBorder = 3.0F;
constexpr int kArcSegments = 20;

constexpr float kRewindBarMaxW = 760.0F;
constexpr float kRewindBarMargin = 28.0F;
constexpr float kRewindBarPad = 18.0F;
constexpr float kRewindTrackHeight = 14.0F;
constexpr float kRewindRounding = 12.0F;
constexpr float kRewindBorderW = 1.5F;
constexpr float kRewindGap = 10.0F;
constexpr float kRadialHubInset = 2.0F;
constexpr int kRewindStyleVars = 3;

constexpr float kToastMarginX = 20.0F;
constexpr float kToastMarginY = 20.0F;
constexpr float kToastPadX = 14.0F;
constexpr float kToastPadY = 9.0F;
constexpr float kToastGapY = 8.0F;
constexpr float kToastBarW = 4.0F;
constexpr float kToastRounding = 8.0F;
constexpr float kToastFadeSec = 0.35F;

constexpr float kHudMargin = 16.0F;
constexpr float kHudPadX = 12.0F;
constexpr float kHudPadY = 7.0F;
constexpr float kHudRounding = 8.0F;
constexpr float kHudAlpha = 0.88F;
constexpr float kPausedTopY = 22.0F;

constexpr std::array<const char*, kRadialCount> kRadialLabels = {
    "Resume",       "Quick Save", "Quick Load", "Rewind",
    "Fast-Forward", "Screenshot", "Settings",   "Controls",
};

ImU32 ColAlpha(ImVec4 c, float alpha)
{
    c.w = std::clamp(c.w * alpha, 0.0F, 1.0F);
    return ImGui::ColorConvertFloat4ToU32(c);
}

int PickRadialIndex(ImVec2 center, float stick_x, float stick_y)
{
    float angle = 0.0F;
    bool active = false;
    if ((stick_x * stick_x) + (stick_y * stick_y) >= kRadialStickDeadzone * kRadialStickDeadzone)
    {
        angle = std::atan2(stick_y, stick_x);
        active = true;
    }
    else
    {
        const ImVec2 mouse = ImGui::GetIO().MousePos;
        const float dx = mouse.x - center.x;
        const float dy = mouse.y - center.y;
        const float dist_sq = (dx * dx) + (dy * dy);
        if (dist_sq >= kRadialMouseDeadzone * kRadialMouseDeadzone &&
            dist_sq <=
                (kRadialOuterR + kRadialMouseDeadzone) * (kRadialOuterR + kRadialMouseDeadzone))
        {
            angle = std::atan2(dy, dx);
            active = true;
        }
    }
    if (!active)
    {
        return -1;
    }
    const float sector = kTwoPi / static_cast<float>(kRadialCount);
    float shifted = angle + kHalfPi + (sector * kHalf);
    while (shifted < 0.0F)
    {
        shifted += kTwoPi;
    }
    while (shifted >= kTwoPi)
    {
        shifted -= kTwoPi;
    }
    return static_cast<int>(shifted / sector) % kRadialCount;
}

void DrawRadialWedge(ImDrawList* dl, ImVec2 center, int index, bool hovered)
{
    const float sector = kTwoPi / static_cast<float>(kRadialCount);
    const float a0 = -kHalfPi - (sector * kHalf) + (static_cast<float>(index) * sector);
    const float a1 = a0 + sector;

    const ImU32 fill = hovered ? ImGui::ColorConvertFloat4ToU32(theme::kGoldTint)
                               : ImGui::ColorConvertFloat4ToU32(theme::kCard);
    const ImU32 border = hovered ? ImGui::ColorConvertFloat4ToU32(theme::kGold)
                                 : ImGui::ColorConvertFloat4ToU32(theme::kBorder);

    std::array<ImVec2, (kArcSegments + 1) * 2> poly{};
    for (int s = 0; s <= kArcSegments; ++s)
    {
        const float t = static_cast<float>(s) / static_cast<float>(kArcSegments);
        const float a = a0 + ((a1 - a0) * t);
        poly[static_cast<std::size_t>(s)] = ImVec2(center.x + (std::cos(a) * kRadialOuterR),
                                                   center.y + (std::sin(a) * kRadialOuterR));
        poly[static_cast<std::size_t>((kArcSegments * 2) + 1 - s)] = ImVec2(
            center.x + (std::cos(a) * kRadialInnerR), center.y + (std::sin(a) * kRadialInnerR));
    }
    dl->AddConcavePolyFilled(poly.data(), static_cast<int>(poly.size()), fill);
    dl->PathClear();
    dl->PathArcTo(center, kRadialOuterR, a0, a1, kArcSegments);
    dl->PathStroke(border, hovered ? kRadialArcBorder : kRadialRingBorder, ImDrawFlags_None);

    const float mid = (a0 + a1) * kHalf;
    const char* label = kRadialLabels[static_cast<std::size_t>(index)];
    const ImVec2 txt = ImGui::CalcTextSize(label);
    const ImVec2 p(center.x + (std::cos(mid) * kRadialLabelR) - (txt.x * kHalf),
                   center.y + (std::sin(mid) * kRadialLabelR) - (txt.y * kHalf));
    dl->AddText(p,
                ImGui::ColorConvertFloat4ToU32(hovered ? theme::kGoldBright : theme::kTextPrimary),
                label);
}

}

void DrawRadialQuickMenu(const UiFonts& fonts, RadialMenuState& state, float stick_x, float stick_y,
                         bool& clicked_activate)
{
    clicked_activate = false;
    if (!state.open)
    {
        return;
    }
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    const ImVec2 center(display.x * kHalf, display.y * kHalf);
    state.hovered = PickRadialIndex(center, stick_x, stick_y);

    ImDrawList* dl = ImGui::GetForegroundDrawList();
    DrawBackdropVignette(dl, display, kHalf, false);

    PushUiFont(fonts.semibold);
    for (int i = 0; i < kRadialCount; ++i)
    {
        DrawRadialWedge(dl, center, i, state.hovered == i);
    }
    dl->AddCircleFilled(center, kRadialInnerR - kRadialHubInset,
                        ImGui::ColorConvertFloat4ToU32(theme::kRail));
    dl->AddCircle(center, kRadialInnerR - kRadialHubInset,
                  ImGui::ColorConvertFloat4ToU32(theme::kGold), 0, kRadialRingBorder);

    const char* hub = (state.hovered >= 0 && state.hovered < kRadialCount)
                          ? kRadialLabels[static_cast<std::size_t>(state.hovered)]
                          : "Quick Menu";
    const ImVec2 h_sz = ImGui::CalcTextSize(hub);
    dl->AddText(ImVec2(center.x - (h_sz.x * kHalf), center.y - (h_sz.y * kHalf)),
                ImGui::ColorConvertFloat4ToU32(theme::kGoldBright), hub);
    PopUiFont(fonts.semibold);

    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && state.hovered >= 0)
    {
        clicked_activate = true;
    }
}

void DrawRewindBarContents(const UiFonts& fonts, RewindBarViewData& data)
{
    PushUiFont(fonts.semibold);
    ImGui::TextColored(theme::kGold, "REWIND TIMELINE");
    PopUiFont(fonts.semibold);
    ImGui::SameLine();
    const std::string meta =
        std::format("-{:.1f}s  /  {:.1f}s buffered", data.offset_seconds, data.buffered_seconds);
    const float mw = ImGui::CalcTextSize(meta.c_str()).x;
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() +
                         std::max(0.0F, ImGui::GetContentRegionAvail().x - mw));
    ImGui::TextColored(theme::kTextPrimary, "%s", meta.c_str());

    ImGui::Dummy(ImVec2(0.0F, kRewindGap * kHalf));
    int cur_idx = static_cast<int>(data.cursor);
    const int max_idx = data.frame_count > 0U ? static_cast<int>(data.frame_count - 1U) : 0;
    ImGui::SetNextItemWidth(-1.0F);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0.0F, kRewindTrackHeight * kHalf));
    if (ImGui::SliderInt("##rewind_scrub", &cur_idx, 0, max_idx, ""))
    {
        data.cursor = static_cast<std::size_t>(std::clamp(cur_idx, 0, max_idx));
        data.changed = true;
    }
    ImGui::PopStyleVar();

    ImGui::Dummy(ImVec2(0.0F, kRewindGap * kHalf));
    if (DrawPrimaryButton("Resume Here (Enter)"))
    {
        data.confirm = true;
    }
    ImGui::SameLine();
    if (DrawSecondaryButton("Cancel (Esc)"))
    {
        data.cancel = true;
    }
    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    ImGui::TextColored(theme::kTextSecondary, "  Left/Right or L1/R1 to scrub");
}

void DrawRewindTimelineBar(const UiFonts& fonts, RewindBarViewData& data)
{
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    const float bar_w = std::min(kRewindBarMaxW, display.x - (kRewindBarMargin * 2.0F));
    const float pos_x = (display.x - bar_w) * kHalf;

    ImGui::SetNextWindowPos(ImVec2(pos_x, display.y - kRewindBarMargin), ImGuiCond_Always,
                            ImVec2(0.0F, 1.0F));
    ImGui::SetNextWindowSize(ImVec2(bar_w, 0.0F), ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(kRewindBarPad, kRewindBarPad));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, kRewindRounding);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, theme::kRail);
    ImGui::PushStyleColor(ImGuiCol_Border, theme::kGold);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, kRewindBorderW);

    constexpr ImGuiWindowFlags kFlags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                                        ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse;
    if (ImGui::Begin("##rewind_bar", nullptr, kFlags))
    {
        DrawRewindBarContents(fonts, data);
    }
    ImGui::End();
    ImGui::PopStyleVar(kRewindStyleVars);
    ImGui::PopStyleColor(2);
}

void DrawOsdToasts(const UiFonts& fonts, std::span<const OsdToast> toasts)
{
    if (toasts.empty())
    {
        return;
    }
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    PushUiFont(fonts.regular);

    float y = display.y - kToastMarginY;
    for (std::size_t i = toasts.size(); i > 0U; --i)
    {
        const OsdToast& toast = toasts[i - 1U];
        const float fade_out = std::clamp(toast.remaining_sec / kToastFadeSec, 0.0F, 1.0F);
        const float elapsed = toast.total_sec - toast.remaining_sec;
        const float fade_in = std::clamp(elapsed / (kToastFadeSec * kHalf), 0.0F, 1.0F);
        const float alpha = std::min(fade_in, fade_out);
        if (alpha <= 0.0F)
        {
            continue;
        }
        const ImVec2 txt = ImGui::CalcTextSize(toast.text.c_str());
        const float w = txt.x + (kToastPadX * 2.0F) + kToastBarW;
        const float h = txt.y + (kToastPadY * 2.0F);
        const ImVec2 p0(kToastMarginX, y - h);
        const ImVec2 p1(kToastMarginX + w, y);
        dl->AddRectFilled(p0, p1, ColAlpha(theme::kRail, alpha * kHudAlpha), kToastRounding);
        dl->AddRect(p0, p1, ColAlpha(theme::kBorder, alpha), kToastRounding);
        dl->AddRectFilled(p0, ImVec2(p0.x + kToastBarW, p1.y), ColAlpha(toast.accent, alpha),
                          kToastRounding, ImDrawFlags_RoundCornersLeft);
        dl->AddText(ImVec2(p0.x + kToastBarW + kToastPadX, p0.y + kToastPadY),
                    ColAlpha(theme::kTextPrimary, alpha), toast.text.c_str());
        y -= h + kToastGapY;
    }

    PopUiFont(fonts.regular);
}

void DrawPerfHudPill(const UiFonts& fonts, const RuntimeMetrics& metrics, bool fast_forward,
                     unsigned ff_speed)
{
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    PushUiFont(fonts.small);
    std::string text =
        std::format("{:.1f} FPS  •  {:.1f} ms  •  Audio {:.0f} ms  •  {}x", metrics.display_fps,
                    metrics.frame_avg_ms, metrics.audio.ring_fill_ms, metrics.internal_res);
    if (fast_forward)
    {
        text += std::format("  •  FF {}x", ff_speed);
    }
    const ImVec2 txt = ImGui::CalcTextSize(text.c_str());
    const float w = txt.x + (kHudPadX * 2.0F);
    const float h = txt.y + (kHudPadY * 2.0F);
    const ImVec2 p0(display.x - kHudMargin - w, kHudMargin);
    const ImVec2 p1(display.x - kHudMargin, kHudMargin + h);
    dl->AddRectFilled(p0, p1, ColAlpha(theme::kRail, kHudAlpha), kHudRounding);
    dl->AddRect(p0, p1, ColAlpha(fast_forward ? theme::kGold : theme::kBorder, 1.0F), kHudRounding);
    dl->AddText(
        ImVec2(p0.x + kHudPadX, p0.y + kHudPadY),
        ImGui::ColorConvertFloat4ToU32(fast_forward ? theme::kGoldBright : theme::kTextPrimary),
        text.c_str());
    PopUiFont(fonts.small);
}

void DrawPausedPill(const UiFonts& fonts)
{
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    PushUiFont(fonts.semibold);
    const char* label = "PAUSED   •   P Resume   •   Esc Menu";
    const ImVec2 txt = ImGui::CalcTextSize(label);
    const float w = txt.x + (kHudPadX * 2.0F);
    const float h = txt.y + (kHudPadY * 2.0F);
    const ImVec2 p0((display.x - w) * kHalf, kPausedTopY);
    const ImVec2 p1(p0.x + w, p0.y + h);
    dl->AddRectFilled(p0, p1, ColAlpha(theme::kRail, kHudAlpha), kHudRounding);
    dl->AddRect(p0, p1, ImGui::ColorConvertFloat4ToU32(theme::kGold), kHudRounding);
    dl->AddText(ImVec2(p0.x + kHudPadX, p0.y + kHudPadY),
                ImGui::ColorConvertFloat4ToU32(theme::kGoldBright), label);
    PopUiFont(fonts.semibold);
}

}
