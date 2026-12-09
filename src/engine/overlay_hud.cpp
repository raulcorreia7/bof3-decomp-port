#include "psx/audio.h"
#include "psx/pad_bits.h"
#include "psx/video.h"

#include "engine/metrics.h"
#include "engine/options.h"
#include "engine/overlay_views.h"
#include "engine/ui/canvas.h"
#include "engine/ui/prompts.h"
#include "engine/ui_theme.h"
#include <imgui.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace engine
{
namespace
{
using ui::Rect;

constexpr float kHalf = 0.5F;
constexpr float kDouble = 2.0F;
constexpr float kTargetMs = 16.667F;
constexpr float kSpikeFactor = 1.5F;
constexpr float kToastFadeSec = 0.35F;
constexpr int kHudSimple = 1;
constexpr int kGraphSamples = 240;
constexpr ImVec4 kWarn{0.96F, 0.66F, 0.26F, 1.0F};
constexpr ImVec4 kLine{0.86F, 0.88F, 0.92F, 0.95F};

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

struct Cell
{
    std::string label;
    std::string value;
    bool bad = false;
};

struct Group
{
    const char* name = "";
    std::vector<Cell> cells;
};

struct Hud
{
    float fh = 12.0F;
    float pad = 7.0F;
    float alpha = 0.6F;
    std::string text_color_note;
};

std::string SpeedText(bool ff, unsigned speed)
{
    if (!ff)
    {
        return "1x";
    }
    return speed == kUncappedFastForwardSpeed ? "Max" : std::format("{}x", speed);
}

std::vector<Group> BuildGroups(const RuntimeMetrics& m, bool ff, unsigned ff_speed)
{
    const MetricsSummary& s = m.summary;
    const psx::AudioStats& a = m.audio;
    const auto f1 = [](float v, const char* unit) { return std::format("{:.1f} {}", v, unit); };
    const auto f0 = [](float v, const char* unit) { return std::format("{:.0f} {}", v, unit); };
    return {
        {"Frame",
         {{"Rate", f1(s.display_fps, "fps")},
          {"Frame time", f1(s.avg_ms, "ms")},
          {"1% low", f1(s.one_pct_low_fps, "fps")},
          {"Jitter", f1(s.jitter_ms, "ms")},
          {"Simulation", f1(s.sim_avg_ms, "ms")},
          {"GPU", f1(s.gpu_avg_ms, "ms")},
          {"Present", f1(s.present_avg_ms, "ms")},
          {"Speed", SpeedText(ff, ff_speed)}}},
        {"Video",
         {{"Resolution",
           std::format("{}x{} px", m.display_w * m.internal_res, m.display_h * m.internal_res)},
          {"Internal scale", std::format("{}x", m.internal_res)},
          {"Region", m.is_pal ? "PAL" : "NTSC"},
          {"Pacing", m.driver_vsync ? "VSync" : "Limiter"},
          {"Draw batches", std::to_string(m.gpu_batches)},
          {"Triangles", std::to_string(m.gpu_triangles)}}},
        {"Audio",
         {{"Buffer", f0(a.ring_fill_ms, "ms")},
          {"Latency", f0(a.total_latency_ms, "ms")},
          {"Underruns", std::to_string(a.underruns), a.underruns > 0U},
          {"Overruns", std::to_string(a.overflows), a.overflows > 0U},
          {"Voices", std::to_string(a.active_voices)},
          {"Sample rate", std::format("{} Hz", a.device_sample_rate)},
          {"SPU time", f0(s.spu_avg_us, "us")}}},
        {"System",
         {{"CPU", f1(m.process_cpu_pct, "%")},
          {"RAM", f0(m.ram_used_mb, "MB")},
          {"VRAM", f0(m.vram_used_mb, "MB")},
          {"Disc cache hits", f1(m.cd_cache_hit_pct, "%")},
          {"Rewind buffer", f1(m.rewind_used_mb, "MB")},
          {"Rewind history", f0(m.rewind_seconds, "s")}}},
    };
}

float MaxWidth(const ui::Canvas& c, const std::vector<const Group*>& groups, bool labels, float fh)
{
    float w = 0.0F;
    for (const Group* g : groups)
    {
        w = std::max(w, c.Measure(g->name, fh, true).x);
        for (const Cell& cell : g->cells)
        {
            w = std::max(w, c.Measure(labels ? cell.label : cell.value, fh).x);
        }
    }
    return w;
}

struct Column
{
    std::vector<const Group*> groups;
    float label_w = 0.0F;
    float value_w = 0.0F;

    float Width(float gap) const { return label_w + gap + value_w; }
};

struct Detailed
{
    std::vector<Group> groups;
    std::array<Column, 2> cols;
    float inner_w = 0.0F;
    float gap = 0.0F;
    float line = 0.0F;
    float graph_h = 0.0F;
    float stats_h = 0.0F;
    float width = 0.0F;
    float height = 0.0F;
};

Detailed MeasureDetailed(const ui::Canvas& c, const RuntimeMetrics& m, const Hud& h, bool ff,
                         unsigned ff_speed)
{
    Detailed d;
    d.groups = BuildGroups(m, ff, ff_speed);
    d.gap = h.fh * 1.5F;
    d.line = h.fh * 1.4F;
    d.cols[0].groups = {&d.groups[0], &d.groups[1]};
    d.cols[1].groups = {&d.groups[2], &d.groups[3]};
    float cols_w = h.fh * 4.0F;
    for (Column& col : d.cols)
    {
        col.label_w = MaxWidth(c, col.groups, true, h.fh);
        col.value_w = MaxWidth(c, col.groups, false, h.fh);
        cols_w += col.Width(d.gap);
    }
    const float third = (c.Measure("Avg", h.fh).x + d.gap + c.Measure("99.9 ms", h.fh).x);
    d.inner_w = std::max(cols_w, 3.0F * third);
    d.graph_h = h.fh * 5.0F;
    d.stats_h = d.line;
    float col_h = 0.0F;
    for (const Column& col : d.cols)
    {
        float ch = 0.0F;
        for (const Group* g : col.groups)
        {
            ch += d.line * (1.2F + static_cast<float>(g->cells.size()));
        }
        col_h = std::max(col_h, ch);
    }
    d.width = d.inner_w + (h.pad * kDouble);
    d.height = (h.pad * kDouble) + d.graph_h + d.stats_h + (h.fh * 0.6F) + col_h;
    return d;
}

void DrawCell(const ui::Canvas& c, const Hud& h, float x, float w_label, float w_total, float y,
              const Cell& cell)
{
    const ImU32 val = ui::Color(cell.bad ? kWarn : theme::kTextPrimary);
    c.Text(ImVec2(x, y), h.fh, ui::Color(theme::kTextSecondary), cell.label, false, true);
    const float vw = c.Measure(cell.value, h.fh).x;
    c.Text(ImVec2(x + w_total - vw, y), h.fh, val, cell.value, false, true);
    c.Note(ui::ProbeKind::Label, cell.label,
           Rect{x, y, x + c.Measure(cell.label, h.fh).x, y + h.fh});
    c.Note(ui::ProbeKind::Value, cell.label, Rect{x + w_total - vw, y, x + w_total, y + h.fh});
    (void)w_label;
}

void DrawGraph(const ui::Canvas& c, const Hud& h, const Rect& r, const RuntimeMetrics& m)
{
    c.Fill(r, ui::Color(ImVec4(0.0F, 0.0F, 0.0F, 0.45F), h.alpha + 0.2F), h.fh * 0.3F);
    if (m.tracker == nullptr || m.tracker->Count() < 2U)
    {
        return;
    }
    const std::size_t n = std::min<std::size_t>(m.tracker->Count(), kGraphSamples);
    const std::size_t first = m.tracker->Count() - n;
    float top = kTargetMs * kDouble;
    for (std::size_t i = 0; i < n; ++i)
    {
        top = std::max(top, m.tracker->SampleAt(first + i).total_ms * 1.1F);
    }
    top = std::min(100.0F, std::ceil(top / 10.0F) * 10.0F);
    const auto y_of = [&](float ms)
    { return r.y1 - (std::clamp(ms / top, 0.0F, 1.0F) * (r.H() - 2.0F)) - 1.0F; };
    const float ty = y_of(kTargetMs);
    c.Dl()->AddLine(ImVec2(r.x0, ty), ImVec2(r.x1, ty), ui::Color(theme::kTextSecondary, 0.7F),
                    1.0F);
    const std::string tl = "16.7 ms";
    const ImVec2 tsz = c.Measure(tl, h.fh * 0.8F);
    c.Text(ImVec2(r.x1 - tsz.x - 2.0F, ty - tsz.y - 1.0F), h.fh * 0.8F,
           ui::Color(theme::kTextSecondary), tl, false, true);
    c.Note(ui::ProbeKind::Label, "target",
           Rect{r.x1 - tsz.x - 2.0F, ty - tsz.y - 1.0F, r.x1 - 2.0F, ty - 1.0F});
    const float dx = r.W() / static_cast<float>(kGraphSamples - 1);
    for (std::size_t i = 1; i < n; ++i)
    {
        const float a = m.tracker->SampleAt(first + i - 1).total_ms;
        const float b = m.tracker->SampleAt(first + i).total_ms;
        const float x1 = r.x1 - (static_cast<float>(n - 1 - i) * dx);
        const bool bad = std::max(a, b) > kTargetMs * kSpikeFactor;
        c.Dl()->AddLine(ImVec2(x1 - dx, y_of(a)), ImVec2(x1, y_of(b)),
                        ui::Color(bad ? kWarn : kLine), std::max(1.0F, h.fh * 0.1F));
    }
}

void DrawDetailed(const ui::Canvas& c, const Hud& h, const Detailed& d, const Rect& r,
                  const RuntimeMetrics& m)
{
    c.Fill(r, ui::Color(ImVec4(0.04F, 0.045F, 0.055F, 1.0F), h.alpha), h.fh * 0.5F);
    c.Note(ui::ProbeKind::Region, "hud", r);
    const float x0 = r.x0 + h.pad;
    float y = r.y0 + h.pad;
    const Rect graph{x0, y, x0 + d.inner_w, y + d.graph_h};
    DrawGraph(c, h, graph, m);
    y += d.graph_h;
    const MetricsSummary& s = m.summary;
    const std::array<Cell, 3> stats = {
        {{"Min", std::format("{:.1f} ms", s.min_ms)},
         {"Avg", std::format("{:.1f} ms", s.avg_ms)},
         {"Max", std::format("{:.1f} ms", s.max_ms), s.max_ms > kTargetMs * kSpikeFactor}}};
    const float third = d.inner_w / 3.0F;
    for (std::size_t i = 0; i < stats.size(); ++i)
    {
        const float pad = i == 0 ? 0.0F : h.fh * 0.5F;
        DrawCell(c, h, x0 + (static_cast<float>(i) * third) + pad, 0.0F,
                 third - pad - (h.fh * 0.5F), y + (h.fh * 0.2F), stats[i]);
    }
    y += d.stats_h + (h.fh * 0.6F);
    float cx = x0 + h.fh;
    for (const Column& col : d.cols)
    {
        float cy = y;
        for (const Group* g : col.groups)
        {
            c.Text(ImVec2(cx, cy), h.fh, ui::Color(theme::kAccent), g->name, true, true);
            c.Note(ui::ProbeKind::Label, g->name,
                   Rect{cx, cy, cx + c.Measure(g->name, h.fh, true).x, cy + h.fh});
            cy += d.line * 1.2F;
            for (const Cell& cell : g->cells)
            {
                DrawCell(c, h, cx, col.label_w, col.Width(d.gap), cy, cell);
                cy += d.line;
            }
        }
        cx += col.Width(d.gap) + (h.fh * 2.0F);
    }
}

struct Simple
{
    std::vector<Cell> parts;
    float width = 0.0F;
    float height = 0.0F;
    float gap = 0.0F;
};

Simple MeasureSimple(const ui::Canvas& c, const RuntimeMetrics& m, const Hud& h, bool ff,
                     unsigned ff_speed)
{
    Simple s;
    s.gap = h.fh * 1.2F;
    s.parts.push_back({"", std::format("{:.0f} fps", m.summary.display_fps)});
    s.parts.push_back({"", std::format("{:.1f} ms", m.summary.avg_ms)});
    if (ff)
    {
        s.parts.push_back({"", SpeedText(true, ff_speed)});
    }
    if (m.warn_audio || m.warn_frames || m.warn_rewind)
    {
        s.parts.push_back(
            {"",
             std::string("! ") +
                 (m.warn_audio ? "audio" : (m.warn_frames ? "frames" : "rewind full")),
             true});
    }
    s.width = h.pad * kDouble;
    for (const Cell& p : s.parts)
    {
        s.width += c.Measure(p.value, h.fh, true).x + s.gap;
    }
    s.width -= s.gap;
    s.height = h.fh * 1.3F + (h.pad * kDouble);
    return s;
}

void DrawSimple(const ui::Canvas& c, const Hud& h, const Simple& s, const Rect& r)
{
    c.Fill(r, ui::Color(ImVec4(0.04F, 0.045F, 0.055F, 1.0F), h.alpha), h.fh * 0.5F);
    c.Note(ui::ProbeKind::Region, "hud", r);
    float x = r.x0 + h.pad;
    for (const Cell& p : s.parts)
    {
        const float w = c.Measure(p.value, h.fh, true).x;
        c.Text(ImVec2(x, r.y0 + h.pad), h.fh, ui::Color(p.bad ? kWarn : theme::kTextPrimary),
               p.value, true, true);
        c.Note(ui::ProbeKind::Value, p.value,
               Rect{x, r.y0 + h.pad, x + w, r.y0 + h.pad + h.fh * 1.3F});
        x += w + s.gap;
    }
}

float Fade(const OsdToast& t)
{
    const float out = std::clamp(t.remaining_sec / kToastFadeSec, 0.0F, 1.0F);
    const float in =
        std::clamp((t.total_sec - t.remaining_sec) / (kToastFadeSec * kHalf), 0.0F, 1.0F);
    return std::min(in, out);
}

struct ToastBlock
{
    std::vector<std::string> lines;
    std::vector<float> alphas;
    float w = 0.0F;
    float h = 0.0F;
};

ToastBlock MeasureToasts(const ui::Canvas& c, std::span<const OsdToast> toasts, float f, float pad,
                         float max_w)
{
    ToastBlock b;
    for (const OsdToast& t : toasts)
    {
        const float a = Fade(t);
        if (a <= 0.0F)
        {
            continue;
        }
        b.lines.push_back(c.Fit(t.text, f, max_w - (pad * kDouble)));
        b.alphas.push_back(a);
        b.w = std::max(b.w, c.Measure(b.lines.back(), f).x + (pad * kDouble));
        b.h += (f * 1.3F) + (pad * kDouble) + (pad * kHalf);
    }
    b.h = std::max(0.0F, b.h - (pad * kHalf));
    return b;
}

void DrawToasts(const ui::Canvas& c, std::span<const OsdToast> toasts, const ToastBlock& b,
                const Rect& r, float f, float pad)
{
    c.Note(ui::ProbeKind::Region, "toasts", r);
    float y = r.y1;
    std::size_t line = b.lines.size();
    for (std::size_t i = toasts.size(); i > 0U && line > 0U; --i)
    {
        const OsdToast& t = toasts[i - 1U];
        if (Fade(t) <= 0.0F)
        {
            continue;
        }
        --line;
        const float h = (f * 1.3F) + (pad * kDouble);
        const Rect box{r.x0, y - h, r.x0 + c.Measure(b.lines[line], f).x + (pad * kDouble), y};
        c.Fill(box, ui::Color(theme::kRail, b.alphas[line] * 0.92F), f * 0.4F);
        c.Fill(Rect{box.x0, box.y0, box.x0 + c.Px(3.0F), box.y1},
               ui::Color(t.accent, b.alphas[line]), f * 0.4F);
        c.Text(ImVec2(box.x0 + pad, box.y0 + pad), f,
               ui::Color(theme::kTextPrimary, b.alphas[line]), b.lines[line]);
        c.Note(ui::ProbeKind::Label, "toast",
               Rect{box.x0 + pad, box.y0 + pad, box.x1 - pad, box.y1 - pad});
        y = box.y0 - (pad * kHalf);
    }
}

struct InputChip
{
    std::uint16_t bit = 0;
    const char* label = nullptr;
};

constexpr std::array<InputChip, 14> kInputChips = {{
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

void DrawRewindBar(const ui::Canvas& c, const HudScene& s, const Rect& r, float f, float pad)
{
    RewindBarViewData& d = *s.rewind;
    const bool dim = s.device == ui::Device::Keyboard;
    (void)dim;
    c.Fill(r, ui::Color(theme::kRail, 0.96F), f * 0.6F);
    c.Border(r, ui::Color(theme::kAccent), 1.0F, f * 0.6F);
    c.Note(ui::ProbeKind::Region, "rewind", r);
    const std::string title = "Rewind";
    c.Text(ImVec2(r.x0 + pad, r.y0 + pad), f, ui::Color(theme::kAccent), title, true);
    c.Note(ui::ProbeKind::Label, "rewind-title",
           Rect{r.x0 + pad, r.y0 + pad, r.x0 + pad + c.Measure(title, f, true).x, r.y0 + pad + f});
    const std::string meta =
        std::format("-{:.1f} s of {:.1f} s", d.offset_seconds, d.buffered_seconds);
    const float mw = c.Measure(meta, f).x;
    c.Text(ImVec2(r.x1 - pad - mw, r.y0 + pad), f, ui::Color(theme::kTextPrimary), meta);
    c.Note(ui::ProbeKind::Value, "rewind-meta",
           Rect{r.x1 - pad - mw, r.y0 + pad, r.x1 - pad, r.y0 + pad + f});
    const float ty = r.y0 + pad + (f * 1.8F);
    const Rect track{r.x0 + pad, ty, r.x1 - pad, ty + (f * 0.7F)};
    c.Fill(track, ui::Color(theme::kBorder), track.H() * kHalf);
    const std::size_t max_idx = d.frame_count > 0U ? d.frame_count - 1U : 0U;
    const float t =
        max_idx > 0U ? static_cast<float>(d.cursor) / static_cast<float>(max_idx) : 1.0F;
    const float tx = track.x0 + (track.W() * t);
    c.Fill(Rect{track.x0, track.y0, tx, track.y1}, ui::Color(theme::kAccent), track.H() * kHalf);
    c.Dl()->AddCircleFilled(ImVec2(tx, (track.y0 + track.y1) * kHalf), track.H() * 0.9F,
                            ui::Color(theme::kTextPrimary));
    const ImGuiIO& io = ImGui::GetIO();
    const bool click = ImGui::IsMouseClicked(ImGuiMouseButton_Left);
    if (click && Rect{track.x0, track.y0 - f, track.x1, track.y1 + f}.Contains(io.MousePos) &&
        max_idx > 0U)
    {
        const float u = std::clamp((io.MousePos.x - track.x0) / track.W(), 0.0F, 1.0F);
        d.cursor = static_cast<std::size_t>(std::lround(u * static_cast<float>(max_idx)));
        d.changed = true;
    }
    const float by = track.y1 + f;
    float bx = r.x0 + pad;
    static constexpr std::array<const char*, 2> kLabels = {"Resume here", "Cancel"};
    for (std::size_t i = 0; i < kLabels.size(); ++i)
    {
        const float bw = c.Measure(kLabels[i], f, true).x + (f * 1.6F);
        const Rect b{bx, by, bx + bw, by + (f * 2.0F)};
        const bool hot = b.Contains(io.MousePos);
        c.Fill(b, ui::Color(hot ? theme::kCardActive : theme::kCard), f * 0.4F);
        c.Border(b, ui::Color(i == 0 ? theme::kAccent : theme::kBorder), 1.0F, f * 0.4F);
        c.Text(ImVec2(b.x0 + (f * 0.8F), b.y0 + (f * 0.5F)), f, ui::Color(theme::kTextPrimary),
               kLabels[i], true);
        c.Note(ui::ProbeKind::Label, kLabels[i],
               Rect{b.x0 + (f * 0.8F), b.y0 + (f * 0.5F), b.x1 - (f * 0.8F), b.y1 - (f * 0.5F)});
        if (click && hot)
        {
            (i == 0 ? d.confirm : d.cancel) = true;
        }
        bx = b.x1 + (f * 0.6F);
    }
    const Rect hints{bx + f, by, r.x1 - pad, by + (f * 2.0F)};
    ui::DrawHints(c, hints, f * 0.85F, ui::kRewindHints, *s.bindings, s.device);
}

}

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

void DrawHudScene(const ui::Canvas& c, const HudScene& s)
{
    const ui::UiFrame& fr = c.Frame();
    const float margin = c.Px(12.0F);
    ui::Placer placer(fr.Window(), c.Px(6.0F));
    const float f = c.Px(15.0F);
    const float pad = f * 0.7F;
    if (s.banner)
    {
        const std::string label = "PAUSED";
        const float lw = c.Measure(label, f, true).x;
        const ui::Rect probe =
            ui::DrawHints(c, ui::Rect{0.0F, 0.0F, fr.size.x, f * 2.0F}, f * 0.85F, ui::kPauseHints,
                          *s.bindings, s.device, false);
        const float hw = probe.W();
        const float w = (pad * 2.0F) + lw + (hw > 0.0F ? f + hw : 0.0F);
        const Rect r =
            placer.Place(ui::Anchor::TopCenter, ImVec2(w, (f * 1.3F) + (pad * 2.0F)), margin);
        if (!r.Empty())
        {
            c.Fill(r, ui::Color(theme::kRail, 0.94F), f * 0.5F);
            c.Border(r, ui::Color(theme::kAccent), 1.0F, f * 0.5F);
            c.Text(ImVec2(r.x0 + pad, r.y0 + pad), f, ui::Color(theme::kTextPrimary), label, true);
            c.Note(ui::ProbeKind::Region, "banner", r);
            c.Note(ui::ProbeKind::Label, "paused",
                   Rect{r.x0 + pad, r.y0 + pad, r.x0 + pad + lw, r.y1 - pad});
            ui::DrawHints(c, Rect{r.x0 + pad + lw + f, r.y0, r.x1 - pad, r.y1}, f * 0.85F,
                          ui::kPauseHints, *s.bindings, s.device);
        }
    }
    if (s.rewind != nullptr)
    {
        const float w = std::min(fr.size.x - (margin * 2.0F),
                                 std::clamp(fr.size.x * 0.62F, c.Px(420.0F), c.Px(860.0F)));
        const Rect r =
            placer.Place(ui::Anchor::BottomCenter, ImVec2(w, (pad * 2.0F) + (f * 5.0F)), margin);
        if (!r.Empty())
        {
            DrawRewindBar(c, s, r, f, pad);
        }
    }
    if (s.level > 0 && s.metrics != nullptr)
    {
        Hud h;
        h.fh = std::max(fr.size.y / 50.0F, 11.0F * fr.dpi);
        h.pad = h.fh * 0.6F;
        h.alpha = std::clamp(static_cast<float>(s.opacity) / 100.0F, 0.0F, 1.0F);
        const bool bottom = s.corner >= 2;
        const ui::Anchor anchor =
            bottom ? (s.corner == 2 ? ui::Anchor::BottomLeft : ui::Anchor::BottomRight)
                   : (s.corner == 0 ? ui::Anchor::TopLeft : ui::Anchor::TopRight);
        const float zone_y = fr.game.y0 + (fr.game.H() * 0.62F);
        const std::array<Rect, 1> zone = {Rect{fr.game.x0, zone_y, fr.game.x1, fr.game.y1}};
        const std::span<const Rect> avoid =
            bottom && !fr.game.Empty() ? std::span<const Rect>(zone) : std::span<const Rect>();
        Rect r{};
        if (s.level > kHudSimple)
        {
            const Detailed d = MeasureDetailed(c, *s.metrics, h, s.fast_forward, s.ff_speed);
            if (d.width <= fr.size.x * 0.6F && d.height <= fr.size.y - (margin * 2.0F))
            {
                r = placer.Place(anchor, ImVec2(d.width, d.height), margin, avoid);
                if (!r.Empty())
                {
                    DrawDetailed(c, h, d, r, *s.metrics);
                }
            }
        }
        if (r.Empty())
        {
            const Simple sm = MeasureSimple(c, *s.metrics, h, s.fast_forward, s.ff_speed);
            r = placer.Place(anchor, ImVec2(sm.width, sm.height), margin, avoid);
            if (!r.Empty())
            {
                DrawSimple(c, h, sm, r);
            }
        }
    }
    if (s.input_display)
    {
        const float fs = f * 0.9F;
        const float gap = fs * 0.5F;
        float w = pad * 2.0F;
        for (const InputChip& chip : kInputChips)
        {
            w += c.Measure(chip.label, fs).x + gap;
        }
        const Rect r = placer.Place(ui::Anchor::BottomRight,
                                    ImVec2(w - gap + pad, (fs * 1.3F) + (pad * 2.0F)), margin);
        if (!r.Empty())
        {
            c.Fill(r, ui::Color(theme::kRail, 0.9F), fs * 0.5F);
            c.Note(ui::ProbeKind::Region, "input", r);
            float x = r.x0 + pad;
            for (const InputChip& chip : kInputChips)
            {
                const float cw = c.Measure(chip.label, fs).x;
                const bool on = (s.pad_mask & chip.bit) != 0U;
                c.Text(ImVec2(x, r.y0 + pad), fs,
                       ui::Color(on ? theme::kAccent : theme::kTextMuted), chip.label);
                c.Note(ui::ProbeKind::Label, chip.label, Rect{x, r.y0 + pad, x + cw, r.y1 - pad});
                x += cw + gap;
            }
        }
    }
    if (!s.toasts.empty())
    {
        const ToastBlock b = MeasureToasts(c, s.toasts, f, pad, fr.size.x * 0.5F);
        if (!b.lines.empty())
        {
            const Rect r = placer.Place(ui::Anchor::BottomLeft, ImVec2(b.w, b.h), margin);
            if (!r.Empty())
            {
                DrawToasts(c, s.toasts, b, r, f, pad);
            }
        }
    }
}

}
