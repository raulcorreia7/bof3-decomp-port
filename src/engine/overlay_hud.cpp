#include "engine/options.h"
#include "engine/overlay_views.h"
#include "engine/ui_fonts.h"
#include "engine/ui_theme.h"
#include <imgui.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <format>
#include <numbers>
#include <span>
#include <string>
#include <string_view>

namespace engine
{
namespace
{
constexpr int kRadialMainCount = 8;
constexpr int kRadialSpeedCount = 6;
constexpr float kTwoPi = 2.0F * std::numbers::pi_v<float>;
constexpr float kHalfPi = 0.5F * std::numbers::pi_v<float>;
constexpr float kHalf = 0.5F;
constexpr float kRadialRadiusFrac = 0.24F;
constexpr float kRadialInnerFrac = 0.36F;
constexpr float kRadialLabelFrac = 0.69F;
constexpr float kRadialMinOuterR = 130.0F;
constexpr float kRadialMaxOuterR = 260.0F;
constexpr float kRadialStickDeadzone = 0.35F;
constexpr float kRadialRingBorder = 1.5F;
constexpr float kRadialArcBorder = 2.5F;
constexpr int kArcSegments = 20;

constexpr float kRewindBarMinW = 360.0F;
constexpr float kRewindBarMaxW = 860.0F;
constexpr float kRewindBarFrac = 0.62F;
constexpr float kRewindBarMargin = 24.0F;
constexpr float kRewindBarPad = 16.0F;
constexpr float kRewindTrackHeight = 12.0F;
constexpr float kRewindRounding = 8.0F;
constexpr float kRewindBorderW = 1.0F;
constexpr float kRewindGap = 10.0F;
constexpr float kRadialHubInset = 2.0F;
constexpr int kRewindStyleVars = 3;

constexpr float kToastMarginX = 18.0F;
constexpr float kToastMarginY = 18.0F;
constexpr float kToastPadX = 14.0F;
constexpr float kToastPadY = 8.0F;
constexpr float kToastGapY = 8.0F;
constexpr float kToastBarW = 3.0F;
constexpr float kToastRounding = 6.0F;
constexpr float kToastFadeSec = 0.35F;

constexpr float kHudMargin = 14.0F;
constexpr float kHudPadX = 12.0F;
constexpr float kHudPadY = 7.0F;
constexpr float kHudRounding = 6.0F;
constexpr float kHudAlpha = 0.88F;
constexpr float kPausedTopY = 20.0F;
constexpr float kFullHudWidth = 340.0F;
constexpr float kSparkHeight = 32.0F;
constexpr float kSparkRounding = 4.0F;
constexpr float kSparkLineWidth = 1.2F;
constexpr float kSparkPadTop = 2.0F;
constexpr float kSparkPadBottom = 8.0F;
constexpr float kSparkMaxMs = 33.33F;
constexpr float kLineGapY = 3.0F;
constexpr float kFullHudExtraH = 14.0F;

constexpr std::array<const char*, kRadialMainCount> kRadialMainLabels = {
    "Resume",       "Quick Save", "Quick Load", "Rewind",
    "Fast-Forward", "Screenshot", "Settings",   "Controls",
};

constexpr std::array<const char*, kRadialSpeedCount> kRadialSpeedLabels = {
    "1x Normal", "2x", "3x", "4x", "8x", "Max",
};

ImU32 ColAlpha(ImVec4 c, float alpha)
{
    c.w = std::clamp(c.w * alpha, 0.0F, 1.0F);
    return ImGui::ColorConvertFloat4ToU32(c);
}

struct RadialGeometry
{
    float outer_r = 0.0F;
    float inner_r = 0.0F;
    float label_r = 0.0F;
};

RadialGeometry ComputeRadialGeometry(ImVec2 display)
{
    const float outer = std::clamp(std::min(display.x, display.y) * kRadialRadiusFrac,
                                   kRadialMinOuterR, kRadialMaxOuterR);
    return RadialGeometry{
        .outer_r = outer,
        .inner_r = outer * kRadialInnerFrac,
        .label_r = outer * kRadialLabelFrac,
    };
}

int PickRadialIndex(ImVec2 center, const RadialGeometry& geom, int count, float stick_x,
                    float stick_y)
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
        const float min_r = geom.inner_r * kHalf;
        const float max_r = geom.outer_r + min_r;
        if (dist_sq >= min_r * min_r && dist_sq <= max_r * max_r)
        {
            angle = std::atan2(dy, dx);
            active = true;
        }
    }
    if (!active)
    {
        return -1;
    }
    const float sector = kTwoPi / static_cast<float>(count);
    float shifted = angle + kHalfPi + (sector * kHalf);
    while (shifted < 0.0F)
    {
        shifted += kTwoPi;
    }
    while (shifted >= kTwoPi)
    {
        shifted -= kTwoPi;
    }
    return static_cast<int>(shifted / sector) % count;
}

void DrawRadialWedge(ImDrawList* dl, ImVec2 center, const RadialGeometry& geom, int index,
                     int count, const char* label, bool hovered)
{
    const float sector = kTwoPi / static_cast<float>(count);
    const float a0 = -kHalfPi - (sector * kHalf) + (static_cast<float>(index) * sector);
    const float a1 = a0 + sector;

    const ImU32 fill = hovered ? ImGui::ColorConvertFloat4ToU32(theme::kCardActive)
                               : ImGui::ColorConvertFloat4ToU32(theme::kCard);
    const ImU32 border = hovered ? ImGui::ColorConvertFloat4ToU32(theme::kAccent)
                                 : ImGui::ColorConvertFloat4ToU32(theme::kBorder);

    std::array<ImVec2, static_cast<std::size_t>(kArcSegments + 1) * 2U> poly{};
    for (int s = 0; s <= kArcSegments; ++s)
    {
        const float t = static_cast<float>(s) / static_cast<float>(kArcSegments);
        const float a = a0 + ((a1 - a0) * t);
        poly[static_cast<std::size_t>(s)] = ImVec2(center.x + (std::cos(a) * geom.outer_r),
                                                   center.y + (std::sin(a) * geom.outer_r));
        poly[static_cast<std::size_t>((kArcSegments * 2) + 1 - s)] = ImVec2(
            center.x + (std::cos(a) * geom.inner_r), center.y + (std::sin(a) * geom.inner_r));
    }
    dl->AddConcavePolyFilled(poly.data(), static_cast<int>(poly.size()), fill);
    dl->PathClear();
    dl->PathArcTo(center, geom.outer_r, a0, a1, kArcSegments);
    dl->PathStroke(border, hovered ? kRadialArcBorder : kRadialRingBorder, ImDrawFlags_None);

    const float mid = (a0 + a1) * kHalf;
    const ImVec2 txt = ImGui::CalcTextSize(label);
    const ImVec2 p(center.x + (std::cos(mid) * geom.label_r) - (txt.x * kHalf),
                   center.y + (std::sin(mid) * geom.label_r) - (txt.y * kHalf));
    dl->AddText(p, ImGui::ColorConvertFloat4ToU32(hovered ? theme::kAccent : theme::kTextPrimary),
                label);
}

std::string FormatFfSpeedTag(unsigned ff_speed)
{
    if (ff_speed == kUncappedFastForwardSpeed)
    {
        return "Max";
    }
    return std::format("{}x", ff_speed);
}

void DrawHudRow(ImDrawList* dl, float x0, float x1, float& y, std::string_view label,
                const std::string& val, ImVec4 val_col = theme::kTextPrimary)
{
    const std::string lbl(label);
    const ImVec2 sz = ImGui::CalcTextSize(val.c_str());
    dl->AddText(ImVec2(x0, y), ImGui::ColorConvertFloat4ToU32(theme::kTextSecondary), lbl.c_str());
    dl->AddText(ImVec2(x1 - sz.x, y), ImGui::ColorConvertFloat4ToU32(val_col), val.c_str());
    y += sz.y + kLineGapY;
}

void DrawMiniSparkline(ImDrawList* dl, ImVec2 p0, float width, const RuntimeMetrics& metrics)
{
    const ImVec2 p1(p0.x + width, p0.y + kSparkHeight);
    dl->AddRectFilled(p0, p1, ColAlpha(theme::kBackdropOpaque, kHudAlpha), kSparkRounding);
    dl->AddRect(p0, p1, ImGui::ColorConvertFloat4ToU32(theme::kBorder), kSparkRounding);
    if (metrics.count <= 1U)
    {
        return;
    }
    const float step_x = width / static_cast<float>(RuntimeMetrics::kHistorySize - 1U);
    const std::size_t start = (metrics.head + RuntimeMetrics::kHistorySize - metrics.count) %
                              RuntimeMetrics::kHistorySize;
    for (std::size_t i = 1U; i < metrics.count; ++i)
    {
        const std::size_t a = (start + i - 1U) % RuntimeMetrics::kHistorySize;
        const std::size_t b = (start + i) % RuntimeMetrics::kHistorySize;
        const float x0 = p0.x + (static_cast<float>(i - 1U) * step_x);
        const float x1 = p0.x + (static_cast<float>(i) * step_x);
        const float y0 =
            p1.y - (std::clamp(metrics.frame_ms[a] / kSparkMaxMs, 0.0F, 1.0F) * kSparkHeight);
        const float y1 =
            p1.y - (std::clamp(metrics.frame_ms[b] / kSparkMaxMs, 0.0F, 1.0F) * kSparkHeight);
        dl->AddLine(ImVec2(x0, y0), ImVec2(x1, y1), ImGui::ColorConvertFloat4ToU32(theme::kAccent),
                    kSparkLineWidth);
    }
}

void DrawFullMetricsSubsystems(ImDrawList* dl, float x0, float x1, float& y,
                               const RuntimeMetrics& metrics)
{
    DrawHudRow(dl, x0, x1, y, "VIDEO / GPU",
               std::format("{}x ({}x{})  {}", metrics.internal_res,
                           metrics.display_w * metrics.internal_res,
                           metrics.display_h * metrics.internal_res,
                           metrics.is_pal ? "PAL" : "NTSC"));
    DrawHudRow(dl, x0, x1, y, "Batches / Tris / Haz",
               std::format("{} / {} / {}", metrics.gpu_batches, metrics.gpu_triangles,
                           metrics.gpu_hazard_flushes));
    DrawHudRow(dl, x0, x1, y, "VSync", metrics.driver_vsync ? "Driver" : "Pacer / Off");

    DrawHudRow(dl, x0, x1, y, "AUDIO / SPU",
               std::format("{:.0f} ms (HW {:.0f})  DRC {:.3f}x", metrics.audio.total_latency_ms,
                           metrics.audio.hardware_period_ms, metrics.audio.drc_ratio));
    DrawHudRow(dl, x0, x1, y, "Voices / XRuns",
               std::format("{}/24  •  {}/{}", metrics.audio.active_voices, metrics.audio.underruns,
                           metrics.audio.overflows));

    const std::string ov_name =
        metrics.active_overlay.empty() ? std::string("resident") : metrics.active_overlay;
    DrawHudRow(dl, x0, x1, y, "DISC / OVERLAY",
               std::format("{}  (CD: {}, {:.0f}% hit)", ov_name,
                           metrics.fast_cd_load ? "Fast" : "1x", metrics.cd_cache_hit_pct));
    DrawHudRow(dl, x0, x1, y, "Rewind",
               std::format("{:.1f}/{:.0f} MB ({:.0f}s, {})", metrics.rewind_used_mb,
                           metrics.rewind_budget_mb, metrics.rewind_seconds,
                           metrics.rewind_frames));
    DrawHudRow(dl, x0, x1, y, "INPUT",
               std::format("{}  ({} pad{}, {:.0f} us)",
                           metrics.input_gamepad ? "Gamepad" : "Keyboard",
                           metrics.connected_gamepads, metrics.connected_gamepads == 1 ? "" : "s",
                           metrics.gamepad_poll_us));
}

void DrawFullMetricsPanel(const UiFonts& fonts, const RuntimeMetrics& metrics, bool fast_forward,
                          unsigned ff_speed)
{
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    const float scale = ResponsiveUiScale(display);
    const float margin = kHudMargin * scale;
    const float panel_w = std::min(kFullHudWidth * scale, display.x - (margin * 2.0F));
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    PushUiFont(fonts.small);

    const float line_h = ImGui::GetTextLineHeight() + kLineGapY;
    constexpr int kTotalRows = 13;
    const float panel_h = (kHudPadY * 2.0F) + (static_cast<float>(kTotalRows) * line_h) +
                          kSparkHeight + kFullHudExtraH;
    const ImVec2 p0(display.x - margin - panel_w, margin);
    const ImVec2 p1(display.x - margin, margin + panel_h);
    dl->AddRectFilled(p0, p1, ColAlpha(theme::kRail, kHudAlpha), kHudRounding);
    dl->AddRect(p0, p1,
                ImGui::ColorConvertFloat4ToU32(fast_forward ? theme::kAccent : theme::kBorder),
                kHudRounding);

    const float x0 = p0.x + kHudPadX;
    const float x1 = p1.x - kHudPadX;
    float y = p0.y + kHudPadY;

    const std::string ff_str =
        fast_forward ? std::format("FF {}", FormatFfSpeedTag(ff_speed)) : "1x";
    DrawHudRow(dl, x0, x1, y, "FRAME / ENGINE",
               std::format("{:.1f} FPS  ({:.1f} Hz)  {}", metrics.display_fps,
                           metrics.sim_vblanks_per_sec, ff_str),
               fast_forward ? theme::kAccent : theme::kTextPrimary);
    DrawHudRow(dl, x0, x1, y, "Avg / P99",
               std::format("{:.1f} / {:.1f} ms", metrics.frame_avg_ms, metrics.frame_p99_ms));
    DrawHudRow(dl, x0, x1, y, "Sim / GPU / Present",
               std::format("{:.1f} / {:.1f} / {:.1f} ms", metrics.sim_avg_ms, metrics.gpu_avg_ms,
                           metrics.present_ms));
    DrawMiniSparkline(dl, ImVec2(x0, y + kSparkPadTop), x1 - x0, metrics);
    y += kSparkHeight + kSparkPadBottom;
    DrawFullMetricsSubsystems(dl, x0, x1, y, metrics);

    PopUiFont(fonts.small);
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
    const RadialGeometry geom = ComputeRadialGeometry(display);
    const int count = state.speed_ring ? kRadialSpeedCount : kRadialMainCount;
    const auto labels = state.speed_ring ? std::span<const char* const>(kRadialSpeedLabels)
                                         : std::span<const char* const>(kRadialMainLabels);
    state.hovered = PickRadialIndex(center, geom, count, stick_x, stick_y);

    ImDrawList* dl = ImGui::GetForegroundDrawList();
    DrawBackdropVignette(dl, display, kHalf, false);

    PushUiFont(fonts.semibold);
    for (int i = 0; i < count; ++i)
    {
        DrawRadialWedge(dl, center, geom, i, count, labels[static_cast<std::size_t>(i)],
                        state.hovered == i);
    }
    dl->AddCircleFilled(center, geom.inner_r - kRadialHubInset,
                        ImGui::ColorConvertFloat4ToU32(theme::kRail));
    dl->AddCircle(center, geom.inner_r - kRadialHubInset,
                  ImGui::ColorConvertFloat4ToU32(theme::kAccent), 0, kRadialRingBorder);

    const char* fallback = state.speed_ring ? "FF Speed" : "Quick Menu";
    const char* hub = (state.hovered >= 0 && state.hovered < count)
                          ? labels[static_cast<std::size_t>(state.hovered)]
                          : fallback;
    const ImVec2 h_sz = ImGui::CalcTextSize(hub);
    dl->AddText(ImVec2(center.x - (h_sz.x * kHalf), center.y - (h_sz.y * kHalf)),
                ImGui::ColorConvertFloat4ToU32(theme::kAccent), hub);
    PopUiFont(fonts.semibold);

    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && state.hovered >= 0)
    {
        clicked_activate = true;
    }
}

void DrawRewindBarContents(const UiFonts& fonts, RewindBarViewData& data)
{
    PushUiFont(fonts.semibold);
    ImGui::TextColored(theme::kAccent, "REWIND TIMELINE");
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
    if (DrawPrimaryButton("Resume Here"))
    {
        data.confirm = true;
    }
    ImGui::SameLine();
    if (DrawSecondaryButton("Cancel"))
    {
        data.cancel = true;
    }
    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    const std::string hint =
        std::format("  {} / {} Scrub  •  {} Resume  •  {} Cancel", glyphs::kPsL1, glyphs::kPsR1,
                    glyphs::kPsCross, glyphs::kPsCircle);
    ImGui::TextColored(theme::kTextSecondary, "%s", hint.c_str());
}

void DrawRewindTimelineBar(const UiFonts& fonts, RewindBarViewData& data)
{
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    const float bar_w =
        std::min(std::clamp(display.x * kRewindBarFrac, kRewindBarMinW, kRewindBarMaxW),
                 display.x - (kRewindBarMargin * 2.0F));
    const float pos_x = (display.x - bar_w) * kHalf;

    ImGui::SetNextWindowPos(ImVec2(pos_x, display.y - kRewindBarMargin), ImGuiCond_Always,
                            ImVec2(0.0F, 1.0F));
    ImGui::SetNextWindowSize(ImVec2(bar_w, 0.0F), ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(kRewindBarPad, kRewindBarPad));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, kRewindRounding);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, theme::kRail);
    ImGui::PushStyleColor(ImGuiCol_Border, theme::kAccent);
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
    const float scale = ResponsiveUiScale(display);
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    PushUiFont(fonts.regular);

    float y = display.y - (kToastMarginY * scale);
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
        const ImVec2 p0(kToastMarginX * scale, y - h);
        const ImVec2 p1(p0.x + w, y);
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

void DrawPerfHudPill(const UiFonts& fonts, const RuntimeMetrics& metrics, int hud_mode,
                     bool fast_forward, unsigned ff_speed)
{
    if (hud_mode >= 2)
    {
        DrawFullMetricsPanel(fonts, metrics, fast_forward, ff_speed);
        return;
    }
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    const float scale = ResponsiveUiScale(display);
    const float margin = kHudMargin * scale;
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    PushUiFont(fonts.small);

    std::string text;
    const char* template_str = nullptr;
    if (hud_mode == 1)
    {
        text = std::format("{:5.1f} FPS  •  {:4.1f} ms  •  Audio {:3.0f} ms  •  {}x",
                           metrics.display_fps, metrics.frame_avg_ms, metrics.audio.ring_fill_ms,
                           metrics.internal_res);
        template_str = fast_forward ? "999.9 FPS  •  99.9 ms  •  Audio 999 ms  •  8x  •  FF Max"
                                    : "999.9 FPS  •  99.9 ms  •  Audio 999 ms  •  8x";
        if (fast_forward)
        {
            text += std::format("  •  FF {}", FormatFfSpeedTag(ff_speed));
        }
    }
    else
    {
        text = std::format("FF {}", FormatFfSpeedTag(ff_speed));
        template_str = "FF Max";
    }

    const ImVec2 tmpl_sz = ImGui::CalcTextSize(template_str);
    const ImVec2 txt_sz = ImGui::CalcTextSize(text.c_str());
    const float w = std::max(tmpl_sz.x, txt_sz.x) + (kHudPadX * 2.0F);
    const float h = tmpl_sz.y + (kHudPadY * 2.0F);
    const ImVec2 p0(display.x - margin - w, margin);
    const ImVec2 p1(display.x - margin, margin + h);
    dl->AddRectFilled(p0, p1, ColAlpha(theme::kRail, kHudAlpha), kHudRounding);
    dl->AddRect(p0, p1, ColAlpha(fast_forward ? theme::kAccent : theme::kBorder, 1.0F),
                kHudRounding);
    dl->AddText(ImVec2(p0.x + kHudPadX, p0.y + kHudPadY),
                ImGui::ColorConvertFloat4ToU32(fast_forward ? theme::kAccent : theme::kTextPrimary),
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
    dl->AddRect(p0, p1, ImGui::ColorConvertFloat4ToU32(theme::kAccent), kHudRounding);
    dl->AddText(ImVec2(p0.x + kHudPadX, p0.y + kHudPadY),
                ImGui::ColorConvertFloat4ToU32(theme::kTextPrimary), label);
    PopUiFont(fonts.semibold);
}

}
