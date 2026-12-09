#include "psx/audio.h"
#include "psx/pad_bits.h"
#include "psx/video.h"

#include "engine/metrics.h"
#include "engine/options.h"
#include "engine/overlay_views.h"
#include "engine/ui_fonts.h"
#include "engine/ui_theme.h"
#include <imgui.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <span>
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
constexpr float kHudPadY = 8.0F;
constexpr float kHudRounding = 6.0F;
constexpr float kHudAlpha = 0.90F;
constexpr float kPausedTopY = 20.0F;
constexpr float kCompactHudWidth = 310.0F;
constexpr float kGraphHudWidth = 352.0F;
constexpr float kFullHudWidth = 384.0F;
constexpr float kOscHeight = 56.0F;
constexpr float kAudioGraphHeight = 36.0F;
constexpr float kBudgetBarHeight = 8.0F;
constexpr float kGraphRounding = 4.0F;
constexpr float kGraphLineWidth = 1.5F;
constexpr float kGraphMaxMs = 40.0F;
constexpr float kTarget16Ms = 16.67F;
constexpr float kTarget33Ms = 33.33F;
constexpr float kSpikeThresholdMs = 20.0F;
constexpr float kAudioMaxMs = 60.0F;
constexpr float kAudioTargetMs = 30.0F;
constexpr float kDashLen = 5.0F;
constexpr float kDashGap = 4.0F;
constexpr float kLineGapY = 3.0F;
constexpr float kSectionGapY = 6.0F;
constexpr float kDouble = 2.0F;
constexpr float kGraphInset = 2.0F;
constexpr float kSpikeExtraWidth = 0.4F;
constexpr float kBudgetRounding = 3.0F;
constexpr float kBudgetMinSegW = 0.5F;
constexpr float kUsPerMs = 1000.0F;
constexpr std::size_t kTagBufSize = 16U;
constexpr std::size_t kRowBufSize = 144U;
constexpr int kHudModeHorizontal = 1;
constexpr int kHudModeCompact = 2;
constexpr int kHudModeGraph = 3;
constexpr int kHudModeFull = 4;

constexpr ImVec4 kGraphBg{0.055F, 0.063F, 0.075F, 0.94F};
constexpr ImVec4 kGraphBorder{0.165F, 0.184F, 0.220F, 1.00F};
constexpr ImVec4 kStoneAccent{0.784F, 0.737F, 0.659F, 1.00F};
constexpr ImVec4 kStoneShade{0.784F, 0.737F, 0.659F, 0.14F};
constexpr ImVec4 kTargetLineCol{0.58F, 0.61F, 0.66F, 0.35F};
constexpr ImVec4 kAmberSpike{0.84F, 0.63F, 0.34F, 0.95F};
constexpr ImVec4 kStageSimCol{0.784F, 0.737F, 0.659F, 0.92F};
constexpr ImVec4 kStageGpuCol{0.53F, 0.58F, 0.65F, 0.90F};
constexpr ImVec4 kStagePresentCol{0.31F, 0.35F, 0.41F, 0.90F};
constexpr ImVec4 kAudioLineCol{0.68F, 0.74F, 0.78F, 0.95F};
constexpr ImVec4 kAudioShadeCol{0.68F, 0.74F, 0.78F, 0.14F};

constexpr std::array<const char*, kRadialMainCount> kRadialMainLabels = {
    "Quick Save", "Quick Load", "Rewind", "Fast-Forward", "Cheats", "Screenshot", "Video", "Menu",
};

constexpr std::array<const char*, kRadialSpeedCount> kRadialSpeedLabels = {
    "1x Normal", "2x", "3x", "4x", "8x", "Max",
};

ImU32 ColAlpha(ImVec4 c, float alpha)
{
    c.w = std::clamp(c.w * alpha, 0.0F, 1.0F);
    return ImGui::ColorConvertFloat4ToU32(c);
}

void DrawDashedHLine(ImDrawList* dl, float x0, float x1, float y, ImU32 color)
{
    const float stride = kDashLen + kDashGap;
    const int count = static_cast<int>((x1 - x0) / stride) + 1;
    for (int i = 0; i < count; ++i)
    {
        const float x = x0 + (static_cast<float>(i) * stride);
        if (x >= x1)
        {
            break;
        }
        const float seg_end = std::min(x + kDashLen, x1);
        dl->AddLine(ImVec2(x, y), ImVec2(seg_end, y), color, 1.0F);
    }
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

StackString<kTagBufSize> FormatFfSpeedTag(unsigned ff_speed)
{
    if (ff_speed == kUncappedFastForwardSpeed)
    {
        return FormatStack<kTagBufSize>("Max");
    }
    return FormatStack<kTagBufSize>("{}x", ff_speed);
}

void DrawHudRow(ImDrawList* dl, float x0, float x1, float& y, float line_gap, const char* label,
                const char* val, ImVec4 val_col = theme::kTextPrimary)
{
    const ImVec2 sz = ImGui::CalcTextSize(val);
    dl->AddText(ImVec2(x0, y), ImGui::ColorConvertFloat4ToU32(theme::kTextSecondary), label);
    dl->AddText(ImVec2(x1 - sz.x, y), ImGui::ColorConvertFloat4ToU32(val_col), val);
    y += sz.y + line_gap;
}

void DrawFrametimeHeaderRows(ImDrawList* dl, float x0, float x1, float& y, float line_gap,
                             const RuntimeMetrics& metrics, bool fast_forward, unsigned ff_speed)
{
    const auto ff_tag = FormatFfSpeedTag(ff_speed);
    const auto header_val =
        fast_forward
            ? FormatStack<96>("{:5.1f} FPS  ({:4.1f} Hz)  FF {}", metrics.summary.display_fps,
                              metrics.summary.sim_hz, ff_tag.View())
            : FormatStack<96>("{:5.1f} FPS  ({:4.1f} Hz)  1x", metrics.summary.display_fps,
                              metrics.summary.sim_hz);
    DrawHudRow(dl, x0, x1, y, line_gap, "FRAME", header_val.CStr(),
               fast_forward ? kStoneAccent : theme::kTextPrimary);

    const auto stats_val =
        FormatStack<96>("{:4.1f} ms | 1% {:4.1f} | P99 {:4.1f}", metrics.summary.avg_ms,
                        metrics.summary.one_pct_low_fps, metrics.summary.p99_ms);
    DrawHudRow(dl, x0, x1, y, line_gap, "TIME / 1% / P99", stats_val.CStr());

    const auto sys_val =
        FormatStack<96>("{:4.1f}% | {:4.0f} MB | {:3.0f} MB", metrics.process_cpu_pct,
                        metrics.ram_used_mb, metrics.vram_used_mb);
    DrawHudRow(dl, x0, x1, y, line_gap, "CPU / RAM / VRAM", sys_val.CStr());

    const float spu_ms = metrics.summary.spu_avg_us / kUsPerMs;
    const auto stage_val =
        FormatStack<96>("{:4.1f} | {:4.1f} | {:4.2f} | {:4.1f} ms", metrics.summary.sim_avg_ms,
                        metrics.summary.gpu_avg_ms, spu_ms, metrics.summary.present_avg_ms);
    DrawHudRow(dl, x0, x1, y, line_gap, "SIM/GPU/SPU/PRE", stage_val.CStr());
}

void DrawCompactMetricsRows(ImDrawList* dl, float x0, float x1, float& y, float line_gap,
                            const RuntimeMetrics& metrics)
{
    const auto audio_val =
        FormatStack<96>("{:3.0f} ms | {:2}/24 v | {}x", metrics.audio.ring_fill_ms,
                        metrics.audio.active_voices, metrics.internal_res);
    DrawHudRow(dl, x0, x1, y, line_gap, "AUDIO / RES", audio_val.CStr());
}

void DrawFullMetricsSubsystems(ImDrawList* dl, float x0, float x1, float& y, float line_gap,
                               const RuntimeMetrics& metrics)
{
    const auto pace_val =
        FormatStack<96>("PAC {:4.1f} ms | J {:4.1f} ms | {}", metrics.summary.pace_avg_ms,
                        metrics.summary.jitter_ms, metrics.driver_vsync ? "VSync" : "Pace");
    DrawHudRow(dl, x0, x1, y, line_gap, "PACING / JITTER", pace_val.CStr());

    const auto video_val =
        FormatStack<96>("{}x ({}x{}) {} | {:3}b {:4}t {:2}h", metrics.internal_res,
                        metrics.display_w * metrics.internal_res,
                        metrics.display_h * metrics.internal_res, metrics.is_pal ? "PAL" : "NTSC",
                        metrics.gpu_batches, metrics.gpu_triangles, metrics.gpu_hazard_flushes);
    DrawHudRow(dl, x0, x1, y, line_gap, "VIDEO / DRAW", video_val.CStr());

    const auto audio_val =
        FormatStack<96>("{:3.0f} ms (HW {:2.0f}) | {:4.0f} us | {} Hz",
                        metrics.audio.total_latency_ms, metrics.audio.hardware_period_ms,
                        metrics.summary.spu_avg_us, metrics.audio.device_sample_rate);
    DrawHudRow(dl, x0, x1, y, line_gap, "AUDIO / SPU", audio_val.CStr());

    const auto voice_val =
        FormatStack<96>("{:2}/24 v | xrun {}/{} | DRC {:.3f}x", metrics.audio.active_voices,
                        metrics.audio.underruns, metrics.audio.overflows, metrics.audio.drc_ratio);
    const ImVec4 xrun_col = (metrics.audio.underruns + metrics.audio.overflows) == 0U
                                ? theme::kTextPrimary
                                : kAmberSpike;
    DrawHudRow(dl, x0, x1, y, line_gap, "VOICES / XRUNS", voice_val.CStr(), xrun_col);

    const std::string_view ov_view =
        (metrics.tracker != nullptr && !metrics.tracker->ActiveOverlay().empty())
            ? metrics.tracker->ActiveOverlay()
            : std::string_view("resident");
    const auto disc_val = FormatStack<96>("{:3.0f}% hit | {}", metrics.cd_cache_hit_pct, ov_view);
    DrawHudRow(dl, x0, x1, y, line_gap, "CD / MODULE", disc_val.CStr());

    const auto rewind_val =
        FormatStack<96>("{:4.1f}/{:3.0f} MB ({:2.0f}s) | {} ({:4.0f} us)", metrics.rewind_used_mb,
                        metrics.rewind_budget_mb, metrics.rewind_seconds,
                        metrics.input_gamepad ? "Pad" : "Key", metrics.gamepad_poll_us);
    DrawHudRow(dl, x0, x1, y, line_gap, "REWIND / INPUT", rewind_val.CStr());
}

void DrawVerticalMetricsBody(ImDrawList* dl, float x0, float x1, float& y, float scale,
                             const RuntimeMetrics& metrics, int hud_mode)
{
    const float line_gap = kLineGapY * scale;
    const float sec_gap = kSectionGapY * scale;
    const float osc_h = kOscHeight * scale;
    const float aud_h = kAudioGraphHeight * scale;
    const float bar_h = kBudgetBarHeight * scale;
    if (hud_mode < kHudModeGraph)
    {
        DrawCompactMetricsRows(dl, x0, x1, y, line_gap, metrics);
        return;
    }
    if (metrics.tracker != nullptr)
    {
        DrawFrametimeOscilloscope(dl, ImVec2(x0, y), ImVec2(x1, y + osc_h), *metrics.tracker);
    }
    y += osc_h + sec_gap;
    DrawStageBudgetBar(dl, ImVec2(x0, y), ImVec2(x1, y + bar_h), metrics.summary);
    y += bar_h + sec_gap;
    if (hud_mode >= kHudModeFull)
    {
        if (metrics.tracker != nullptr)
        {
            DrawAudioLatencyGraph(dl, ImVec2(x0, y), ImVec2(x1, y + aud_h), *metrics.tracker);
        }
        y += aud_h + sec_gap;
        DrawFullMetricsSubsystems(dl, x0, x1, y, line_gap, metrics);
    }
}

float HudPanelBaseWidth(int hud_mode) noexcept
{
    if (hud_mode >= kHudModeFull)
    {
        return kFullHudWidth;
    }
    return hud_mode >= kHudModeGraph ? kGraphHudWidth : kCompactHudWidth;
}

int HudPanelTextRows(int hud_mode) noexcept
{
    constexpr int kRowsFull = 10;
    constexpr int kRowsGraph = 4;
    constexpr int kRowsCompact = 5;
    if (hud_mode >= kHudModeFull)
    {
        return kRowsFull;
    }
    return hud_mode >= kHudModeGraph ? kRowsGraph : kRowsCompact;
}

void DrawVerticalMetricsPanel(const UiFonts& fonts, const RuntimeMetrics& metrics, int hud_mode,
                              bool fast_forward, unsigned ff_speed)
{
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    const float scale = ResponsiveUiScale(display);
    const float margin = kHudMargin * scale;
    const float pad_x = kHudPadX * scale;
    const float pad_y = kHudPadY * scale;
    const float line_gap = kLineGapY * scale;
    const float sec_gap = kSectionGapY * scale;
    const bool show_graphs = hud_mode >= kHudModeGraph;
    const bool full_systems = hud_mode >= kHudModeFull;
    const float base_w = HudPanelBaseWidth(hud_mode);
    const float panel_w = std::min(base_w * scale, std::max(1.0F, display.x - (margin * kDouble)));
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    PushUiFont(fonts.small);
    const float line_h = ImGui::GetTextLineHeight() + line_gap;
    const int text_rows = HudPanelTextRows(hud_mode);
    const float graph_h =
        (show_graphs ? ((kOscHeight + kBudgetBarHeight) * scale) + (sec_gap * kDouble) : 0.0F) +
        (full_systems ? (kAudioGraphHeight * scale) + sec_gap : 0.0F);
    const float panel_h = (pad_y * kDouble) + (static_cast<float>(text_rows) * line_h) + graph_h;
    const ImVec2 p0(margin, margin);
    const ImVec2 p1(margin + panel_w, std::min(margin + panel_h, display.y - margin));
    const float rounding = kHudRounding * scale;
    dl->AddRectFilled(p0, p1, ColAlpha(theme::kRail, kHudAlpha), rounding);
    dl->AddRect(p0, p1, ImGui::ColorConvertFloat4ToU32(fast_forward ? kStoneAccent : kGraphBorder),
                rounding);
    float y = p0.y + pad_y;
    dl->PushClipRect(p0, p1, true);
    DrawFrametimeHeaderRows(dl, p0.x + pad_x, p1.x - pad_x, y, line_gap, metrics, fast_forward,
                            ff_speed);
    DrawVerticalMetricsBody(dl, p0.x + pad_x, p1.x - pad_x, y, scale, metrics, hud_mode);
    dl->PopClipRect();
    PopUiFont(fonts.small);
}
}

void DrawFrametimeOscilloscope(ImDrawList* dl, ImVec2 p0, ImVec2 p1, const MetricsTracker& tracker)
{
    const float w = p1.x - p0.x;
    const float h = p1.y - p0.y;
    dl->AddRectFilled(p0, p1, ImGui::ColorConvertFloat4ToU32(kGraphBg), kGraphRounding);
    dl->AddRect(p0, p1, ImGui::ColorConvertFloat4ToU32(kGraphBorder), kGraphRounding);

    const ImU32 target_col = ImGui::ColorConvertFloat4ToU32(kTargetLineCol);
    const float y16 = p1.y - ((kTarget16Ms / kGraphMaxMs) * h);
    const float y33 = p1.y - ((kTarget33Ms / kGraphMaxMs) * h);
    DrawDashedHLine(dl, p0.x + kGraphInset, p1.x - kGraphInset, y16, target_col);
    DrawDashedHLine(dl, p0.x + kGraphInset, p1.x - kGraphInset, y33, target_col);

    const std::size_t n = tracker.Count();
    if (n <= 1U)
    {
        return;
    }

    std::array<ImVec2, MetricsTracker::kHistorySize> pts{};
    const float step_x = w / static_cast<float>(MetricsTracker::kHistorySize - 1U);
    const std::size_t x_offset = MetricsTracker::kHistorySize - n;
    const ImU32 shade_col = ImGui::ColorConvertFloat4ToU32(kStoneShade);
    const ImU32 spike_col = ImGui::ColorConvertFloat4ToU32(kAmberSpike);

    for (std::size_t i = 0U; i < n; ++i)
    {
        const float ms = tracker.SampleAt(i).total_ms;
        const float x = p0.x + (static_cast<float>(x_offset + i) * step_x);
        const float y = p1.y - (std::clamp(ms / kGraphMaxMs, 0.0F, 1.0F) * (h - 2.0F)) - 1.0F;
        pts[i] = ImVec2(x, y);
        if (i > 0U)
        {
            const ImVec2 a = pts[i - 1U];
            const ImVec2 b = pts[i];
            dl->AddQuadFilled(ImVec2(a.x, p1.y - 1.0F), a, b, ImVec2(b.x, p1.y - 1.0F), shade_col);
        }
    }

    dl->AddPolyline(pts.data(), static_cast<int>(n), ImGui::ColorConvertFloat4ToU32(kStoneAccent),
                    kGraphLineWidth, ImDrawFlags_None);

    for (std::size_t i = 1U; i < n; ++i)
    {
        if (tracker.SampleAt(i).total_ms > kSpikeThresholdMs ||
            tracker.SampleAt(i - 1U).total_ms > kSpikeThresholdMs)
        {
            dl->AddLine(pts[i - 1U], pts[i], spike_col, kGraphLineWidth + kSpikeExtraWidth);
        }
    }
}

void DrawAudioLatencyGraph(ImDrawList* dl, ImVec2 p0, ImVec2 p1, const MetricsTracker& tracker)
{
    const float w = p1.x - p0.x;
    const float h = p1.y - p0.y;
    dl->AddRectFilled(p0, p1, ImGui::ColorConvertFloat4ToU32(kGraphBg), kGraphRounding);
    dl->AddRect(p0, p1, ImGui::ColorConvertFloat4ToU32(kGraphBorder), kGraphRounding);

    const float y30 = p1.y - ((kAudioTargetMs / kAudioMaxMs) * h);
    DrawDashedHLine(dl, p0.x + kGraphInset, p1.x - kGraphInset, y30,
                    ImGui::ColorConvertFloat4ToU32(kTargetLineCol));

    const std::size_t n = tracker.Count();
    if (n <= 1U)
    {
        return;
    }
    std::array<ImVec2, MetricsTracker::kHistorySize> pts{};
    const float step_x = w / static_cast<float>(MetricsTracker::kHistorySize - 1U);
    const std::size_t x_offset = MetricsTracker::kHistorySize - n;
    const ImU32 shade_col = ImGui::ColorConvertFloat4ToU32(kAudioShadeCol);
    for (std::size_t i = 0U; i < n; ++i)
    {
        const float ms = tracker.SampleAt(i).audio_fill_ms;
        const float x = p0.x + (static_cast<float>(x_offset + i) * step_x);
        const float y = p1.y - (std::clamp(ms / kAudioMaxMs, 0.0F, 1.0F) * (h - 2.0F)) - 1.0F;
        pts[i] = ImVec2(x, y);
        if (i > 0U)
        {
            const ImVec2 a = pts[i - 1U];
            const ImVec2 b = pts[i];
            dl->AddQuadFilled(ImVec2(a.x, p1.y - 1.0F), a, b, ImVec2(b.x, p1.y - 1.0F), shade_col);
        }
    }
    dl->AddPolyline(pts.data(), static_cast<int>(n), ImGui::ColorConvertFloat4ToU32(kAudioLineCol),
                    kGraphLineWidth, ImDrawFlags_None);
}

void DrawStageBudgetBar(ImDrawList* dl, ImVec2 p0, ImVec2 p1, const MetricsSummary& summary)
{
    dl->AddRectFilled(p0, p1, ImGui::ColorConvertFloat4ToU32(kGraphBg), kBudgetRounding);
    const float total =
        std::max(0.001F, summary.sim_avg_ms + summary.gpu_avg_ms + summary.present_avg_ms);
    const float w = p1.x - p0.x;
    const float sim_w = w * (summary.sim_avg_ms / total);
    const float gpu_w = w * (summary.gpu_avg_ms / total);
    float x = p0.x;
    if (sim_w > kBudgetMinSegW)
    {
        dl->AddRectFilled(ImVec2(x, p0.y), ImVec2(x + sim_w, p1.y),
                          ImGui::ColorConvertFloat4ToU32(kStageSimCol), kBudgetRounding,
                          ImDrawFlags_RoundCornersLeft);
        x += sim_w;
    }
    if (gpu_w > kBudgetMinSegW)
    {
        dl->AddRectFilled(ImVec2(x, p0.y), ImVec2(x + gpu_w, p1.y),
                          ImGui::ColorConvertFloat4ToU32(kStageGpuCol));
        x += gpu_w;
    }
    if (p1.x > x + kBudgetMinSegW)
    {
        dl->AddRectFilled(ImVec2(x, p0.y), p1, ImGui::ColorConvertFloat4ToU32(kStagePresentCol),
                          kBudgetRounding, ImDrawFlags_RoundCornersRight);
    }
    dl->AddRect(p0, p1, ImGui::ColorConvertFloat4ToU32(kGraphBorder), kBudgetRounding);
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
    const auto meta = FormatStack<96>("-{:.1f}s  /  {:.1f}s buffered", data.offset_seconds,
                                      data.buffered_seconds);
    const float mw = ImGui::CalcTextSize(meta.CStr()).x;
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() +
                         std::max(0.0F, ImGui::GetContentRegionAvail().x - mw));
    ImGui::TextColored(theme::kTextPrimary, "%s", meta.CStr());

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
    const auto hint = FormatStack<96>("  {} / {} Scrub  •  {} Resume  •  {} Cancel", glyphs::kPsL1,
                                      glyphs::kPsR1, glyphs::kPsCross, glyphs::kPsCircle);
    ImGui::TextColored(theme::kTextSecondary, "%s", hint.CStr());
}

void DrawRewindTimelineBar(const UiFonts& fonts, RewindBarViewData& data)
{
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    const float scale = ResponsiveUiScale(display);
    const float margin = kRewindBarMargin * scale;
    const float pad = kRewindBarPad * scale;
    const float bar_w = std::min(
        std::clamp(display.x * kRewindBarFrac, kRewindBarMinW * scale, kRewindBarMaxW * scale),
        std::max(1.0F, display.x - (margin * kDouble)));
    const float pos_x = (display.x - bar_w) * kHalf;

    ImGui::SetNextWindowPos(ImVec2(pos_x, display.y - margin), ImGuiCond_Always,
                            ImVec2(0.0F, 1.0F));
    ImGui::SetNextWindowSize(ImVec2(bar_w, 0.0F), ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(pad, pad));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, kRewindRounding * scale);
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
    const float pad_x = kToastPadX * scale;
    const float pad_y = kToastPadY * scale;
    const float bar_w = kToastBarW * scale;
    const float rounding = kToastRounding * scale;
    const float gap_y = kToastGapY * scale;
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
        const float w =
            std::min(txt.x + (pad_x * kDouble) + bar_w, display.x - (kToastMarginX * scale * 2.0F));
        const float h = txt.y + (pad_y * kDouble);
        const ImVec2 p0(kToastMarginX * scale, y - h);
        const ImVec2 p1(p0.x + w, y);
        dl->AddRectFilled(p0, p1, ColAlpha(theme::kRail, alpha * kHudAlpha), rounding);
        dl->AddRect(p0, p1, ColAlpha(theme::kBorder, alpha), rounding);
        dl->AddRectFilled(p0, ImVec2(p0.x + bar_w, p1.y), ColAlpha(toast.accent, alpha), rounding,
                          ImDrawFlags_RoundCornersLeft);
        dl->PushClipRect(p0, p1, true);
        dl->AddText(ImVec2(p0.x + bar_w + pad_x, p0.y + pad_y),
                    ColAlpha(theme::kTextPrimary, alpha), toast.text.c_str());
        dl->PopClipRect();
        y -= h + gap_y;
    }

    PopUiFont(fonts.regular);
}

StackString<kRowBufSize> FormatHorizontalHudText(const RuntimeMetrics& metrics, int hud_mode,
                                                 bool fast_forward, unsigned ff_speed)
{
    const auto ff_tag = FormatFfSpeedTag(ff_speed);
    if (hud_mode == kHudModeHorizontal && fast_forward)
    {
        return FormatStack<kRowBufSize>(
            "{:5.1f} FPS | {:4.1f} ms | 1% {:4.1f} | CPU {:4.1f}% | RAM {:.0f}M | VRAM {:.0f}M | "
            "FF {}",
            metrics.summary.display_fps, metrics.summary.avg_ms, metrics.summary.one_pct_low_fps,
            metrics.process_cpu_pct, metrics.ram_used_mb, metrics.vram_used_mb, ff_tag.View());
    }
    if (hud_mode == kHudModeHorizontal)
    {
        return FormatStack<kRowBufSize>(
            "{:5.1f} FPS | {:4.1f} ms | 1% {:4.1f} | CPU {:4.1f}% | RAM {:.0f}M | VRAM {:.0f}M | "
            "SIM {:.1f} GPU {:.1f} | {}x",
            metrics.summary.display_fps, metrics.summary.avg_ms, metrics.summary.one_pct_low_fps,
            metrics.process_cpu_pct, metrics.ram_used_mb, metrics.vram_used_mb,
            metrics.summary.sim_avg_ms, metrics.summary.gpu_avg_ms, metrics.internal_res);
    }
    return FormatStack<kRowBufSize>("FF {}", ff_tag.View());
}

void DrawPerfHudPill(const UiFonts& fonts, const RuntimeMetrics& metrics, int hud_mode,
                     bool fast_forward, unsigned ff_speed)
{
    if (hud_mode >= kHudModeCompact)
    {
        DrawVerticalMetricsPanel(fonts, metrics, hud_mode, fast_forward, ff_speed);
        return;
    }
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    const float scale = ResponsiveUiScale(display);
    const float margin = kHudMargin * scale;
    const float pad_x = kHudPadX * scale;
    const float pad_y = kHudPadY * scale;
    const float rounding = kHudRounding * scale;
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    PushUiFont(fonts.small);

    const auto text = FormatHorizontalHudText(metrics, hud_mode, fast_forward, ff_speed);
    const float font_sz = ImGui::GetFontSize();
    constexpr float kFfOnlyChars = 7.5F;
    constexpr float kMiniHudChars = 34.0F;
    const float fixed_w = (hud_mode <= 0 ? kFfOnlyChars : kMiniHudChars) * font_sz;
    const float max_w = std::max(1.0F, display.x - (margin * kDouble));
    const float w = std::min(fixed_w + (pad_x * kDouble), max_w);
    const float h = ImGui::GetTextLineHeight() + (pad_y * kDouble);
    const ImVec2 p0(margin, margin);
    const ImVec2 p1(margin + w, margin + h);
    dl->AddRectFilled(p0, p1, ColAlpha(theme::kRail, kHudAlpha), rounding);
    dl->AddRect(p0, p1, ColAlpha(fast_forward ? kStoneAccent : kGraphBorder, 1.0F), rounding);
    dl->PushClipRect(p0, p1, true);
    dl->AddText(ImVec2(p0.x + pad_x, p0.y + pad_y),
                ImGui::ColorConvertFloat4ToU32(fast_forward ? kStoneAccent : theme::kTextPrimary),
                text.CStr());
    dl->PopClipRect();
    PopUiFont(fonts.small);
}

namespace
{
void DrawScanlinesPass(ImDrawList* dl, ImVec2 p0, ImVec2 p1, int disp_h, float alpha)
{
    if (disp_h <= 0 || p1.y <= p0.y)
    {
        return;
    }
    const float step = (p1.y - p0.y) / static_cast<float>(disp_h);
    if (step < kDouble)
    {
        return;
    }
    constexpr float kScanlineThickFrac = 0.35F;
    const ImU32 col = ImGui::ColorConvertFloat4ToU32(ImVec4(0.0F, 0.0F, 0.0F, alpha));
    const float thick = std::max(1.0F, step * kScanlineThickFrac);
    const float start_y = p0.y + (step * kHalf);
    const int rows = static_cast<int>((p1.y - start_y) / step) + 1;
    for (int i = 0; i < rows; ++i)
    {
        const float y = start_y + (static_cast<float>(i) * step);
        if (y >= p1.y)
        {
            break;
        }
        dl->AddLine(ImVec2(p0.x, y), ImVec2(p1.x, y), col, thick);
    }
}

void DrawCrtVignetteAndMask(ImDrawList* dl, ImVec2 p0, ImVec2 p1)
{
    constexpr float kMaskStep = 3.0F;
    constexpr float kMaskAlpha = 0.08F;
    const ImU32 mask_col = ImGui::ColorConvertFloat4ToU32(ImVec4(0.0F, 0.0F, 0.0F, kMaskAlpha));
    const int cols = static_cast<int>((p1.x - p0.x) / kMaskStep) + 1;
    for (int i = 0; i < cols; ++i)
    {
        const float x = p0.x + (static_cast<float>(i) * kMaskStep);
        if (x >= p1.x)
        {
            break;
        }
        dl->AddLine(ImVec2(x, p0.y), ImVec2(x, p1.y), mask_col, 1.0F);
    }
    constexpr float kVignetteFrac = 0.06F;
    constexpr float kVignetteAlpha = 0.32F;
    const float edge = std::min(p1.x - p0.x, p1.y - p0.y) * kVignetteFrac;
    const ImU32 dark = ImGui::ColorConvertFloat4ToU32(ImVec4(0.0F, 0.0F, 0.0F, kVignetteAlpha));
    const ImU32 clear = ImGui::ColorConvertFloat4ToU32(ImVec4(0.0F, 0.0F, 0.0F, 0.0F));
    dl->AddRectFilledMultiColor(p0, ImVec2(p1.x, p0.y + edge), dark, dark, clear, clear);
    dl->AddRectFilledMultiColor(ImVec2(p0.x, p1.y - edge), p1, clear, clear, dark, dark);
    dl->AddRectFilledMultiColor(p0, ImVec2(p0.x + edge, p1.y), dark, clear, clear, dark);
    dl->AddRectFilledMultiColor(ImVec2(p1.x - edge, p0.y), p1, clear, dark, dark, clear);
}

void DrawLcdGridPass(ImDrawList* dl, ImVec2 p0, ImVec2 p1, int disp_w, int disp_h)
{
    constexpr float kLcdAlpha = 0.16F;
    DrawScanlinesPass(dl, p0, p1, disp_h, kLcdAlpha);
    if (disp_w <= 0 || p1.x <= p0.x)
    {
        return;
    }
    const float step_x = (p1.x - p0.x) / static_cast<float>(disp_w);
    if (step_x < kDouble)
    {
        return;
    }
    const ImU32 col = ImGui::ColorConvertFloat4ToU32(ImVec4(0.0F, 0.0F, 0.0F, kLcdAlpha));
    for (int i = 1; i < disp_w; ++i)
    {
        const float x = p0.x + (static_cast<float>(i) * step_x);
        if (x >= p1.x)
        {
            break;
        }
        dl->AddLine(ImVec2(x, p0.y), ImVec2(x, p1.y), col, 1.0F);
    }
}

struct InputPadChip
{
    std::uint16_t bit = 0;
    const char* label = nullptr;
};

constexpr std::array<InputPadChip, 14> kInputPadChips = {{
    {psx::PadBit::kUp, "U"},
    {psx::PadBit::kDown, "D"},
    {psx::PadBit::kLeft, "L"},
    {psx::PadBit::kRight, "R"},
    {psx::PadBit::kCross, "X"},
    {psx::PadBit::kCircle, "O"},
    {psx::PadBit::kSquare, "[]"},
    {psx::PadBit::kTriangle, "/\\"},
    {psx::PadBit::kL1, "L1"},
    {psx::PadBit::kR1, "R1"},
    {psx::PadBit::kL2, "L2"},
    {psx::PadBit::kR2, "R2"},
    {psx::PadBit::kSelect, "SL"},
    {psx::PadBit::kStart, "ST"},
}};
} // namespace

void DrawDisplayPostEffects(const psx::DisplayViewport& vp, int post_shader, float flash_damp_alpha)
{
    if ((post_shader == 0 && flash_damp_alpha <= 0.0F) || vp.w <= 0 || vp.h <= 0)
    {
        return;
    }
    const ImVec2 p0(static_cast<float>(vp.x), static_cast<float>(vp.y));
    const ImVec2 p1(static_cast<float>(vp.x + vp.w), static_cast<float>(vp.y + vp.h));
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    dl->PushClipRect(p0, p1, true);

    constexpr int kPostScanlines = 1;
    constexpr int kPostCrt = 2;
    constexpr int kPostLcd = 3;
    constexpr float kScanlineAlpha = 0.22F;
    constexpr float kCrtScanlineAlpha = 0.28F;
    if (post_shader == kPostScanlines)
    {
        DrawScanlinesPass(dl, p0, p1, vp.disp_h, kScanlineAlpha);
    }
    else if (post_shader == kPostCrt)
    {
        DrawScanlinesPass(dl, p0, p1, vp.disp_h, kCrtScanlineAlpha);
        DrawCrtVignetteAndMask(dl, p0, p1);
    }
    else if (post_shader == kPostLcd)
    {
        DrawLcdGridPass(dl, p0, p1, vp.disp_w, vp.disp_h);
    }

    if (flash_damp_alpha > 0.0F)
    {
        constexpr float kFlashDampScale = 0.55F;
        const float damp = std::clamp(flash_damp_alpha * kFlashDampScale, 0.0F, 1.0F);
        dl->AddRectFilled(p0, p1, ImGui::ColorConvertFloat4ToU32(ImVec4(0.0F, 0.0F, 0.0F, damp)));
    }
    dl->PopClipRect();
}

void DrawInputDisplayHud(const UiFonts& fonts, std::uint16_t pad_mask)
{
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    const float scale = ResponsiveUiScale(display);
    const float margin = kHudMargin * scale;
    const float pad_x = kHudPadX * scale;
    const float pad_y = kHudPadY * scale;
    const float rounding = kHudRounding * scale;
    const float chip_gap = 6.0F * scale;
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    PushUiFont(fonts.small);
    const float line_h = ImGui::GetTextLineHeight();
    float total_w = pad_x * kDouble;
    for (std::size_t i = 0; i < kInputPadChips.size(); ++i)
    {
        total_w += ImGui::CalcTextSize(kInputPadChips[i].label).x;
        if (i + 1U < kInputPadChips.size())
        {
            total_w += chip_gap;
        }
    }
    const float h = line_h + (pad_y * kDouble);
    const ImVec2 p0(std::max(margin, display.x - margin - total_w), display.y - margin - h);
    const ImVec2 p1(std::min(display.x - margin, p0.x + total_w), p0.y + h);
    dl->AddRectFilled(p0, p1, ColAlpha(theme::kRail, kHudAlpha), rounding);
    dl->AddRect(p0, p1, ColAlpha(kGraphBorder, 1.0F), rounding);

    dl->PushClipRect(p0, p1, true);
    float x = p0.x + pad_x;
    const float y = p0.y + pad_y;
    for (const InputPadChip& chip : kInputPadChips)
    {
        const bool active = (pad_mask & chip.bit) != 0U;
        const ImU32 col = ImGui::ColorConvertFloat4ToU32(active ? kStoneAccent : theme::kTextMuted);
        dl->AddText(ImVec2(x, y), col, chip.label);
        x += ImGui::CalcTextSize(chip.label).x + chip_gap;
    }
    dl->PopClipRect();
    PopUiFont(fonts.small);
}

void DrawPausedPill(const UiFonts& fonts)
{
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    const float scale = ResponsiveUiScale(display);
    const float pad_x = kHudPadX * scale;
    const float pad_y = kHudPadY * scale;
    const float rounding = kHudRounding * scale;
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    PushUiFont(fonts.semibold);
    const char* label = "PAUSED   •   P Resume   •   Esc Menu";
    const ImVec2 txt = ImGui::CalcTextSize(label);
    const float w = std::min(txt.x + (pad_x * kDouble), display.x - (kHudMargin * scale * kDouble));
    const float h = txt.y + (pad_y * kDouble);
    const ImVec2 p0((display.x - w) * kHalf, kPausedTopY * scale);
    const ImVec2 p1(p0.x + w, p0.y + h);
    dl->AddRectFilled(p0, p1, ColAlpha(theme::kRail, kHudAlpha), rounding);
    dl->AddRect(p0, p1, ImGui::ColorConvertFloat4ToU32(theme::kAccent), rounding);
    dl->PushClipRect(p0, p1, true);
    dl->AddText(ImVec2(p0.x + pad_x, p0.y + pad_y),
                ImGui::ColorConvertFloat4ToU32(theme::kTextPrimary), label);
    dl->PopClipRect();
    PopUiFont(fonts.semibold);
}

} // namespace engine
