#include "core/math.h"
#include "engine/keybindings.h"
#include "engine/metrics.h"
#include "engine/options.h"
#include "engine/ui/canvas.h"
#include "engine/ui/draw_backend.h"
#include "engine/ui/prompts.h"
#include "engine/ui/theme.h"
#include "engine/ui/views.h"
#include "engine/ui/widgets.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <format>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace engine
{
namespace
{
using ui::Rect;

constexpr float kHalf = 0.5F;
constexpr float kDouble = 2.0F;
constexpr float kToastFadeSec = 0.35F;
constexpr int kHudSimple = 1;
constexpr int kGraphSamples = 240;
constexpr float kStatCols = 3.0F;
constexpr float kDetailGapEm = 1.5F;
constexpr float kDetailLineEm = 1.4F;
constexpr float kDetailColsBaseEm = 4.0F;
constexpr float kGraphHeightEm = 5.0F;
constexpr float kGroupHeaderLines = 1.2F;
constexpr float kDetailSectionGapEm = 0.6F;
constexpr float kStatOffsetYEm = 0.2F;
constexpr float kGraphAlphaBoost = 0.2F;
constexpr float kGraphRadiusEm = 0.3F;
constexpr float kGraphHeadroom = 1.1F;
constexpr float kGraphMaxMs = 100.0F;
constexpr float kGraphStepMs = 10.0F;
constexpr float kTargetLineAlpha = 0.85F;
constexpr float kTargetLabelEm = 0.8F;
constexpr float kGraphLineThickEm = 0.12F;
constexpr float kGraphOutlinePadPx = 2.0F;
constexpr float kSimpleGapEm = 1.2F;
constexpr float kLineBoxEm = 1.3F;
constexpr float kToastBgAlpha = 0.92F;
constexpr float kSmallRadiusEm = 0.4F;
constexpr float kToastAccentBarPx = 3.0F;
constexpr float kRewindBgAlpha = 0.96F;
constexpr float kCardRadiusEm = 0.6F;
constexpr float kRewindTrackYEm = 1.8F;
constexpr float kRewindTrackHEm = 0.7F;
constexpr float kRewindThumbScale = 0.9F;
constexpr float kRewindBtnPadXTotalEm = 1.6F;
constexpr float kRewindBtnPadXEm = 0.8F;
constexpr float kRewindBtnGapEm = 0.6F;
constexpr float kHintFontEm = 0.85F;
constexpr float kHudMarginPx = 12.0F;
constexpr float kPlacerGapPx = 6.0F;
constexpr float kBaseFontPx = 15.0F;
constexpr float kBasePadEm = 0.7F;
constexpr float kBannerBgAlpha = 0.94F;
constexpr float kRewindWidthFrac = 0.62F;
constexpr float kRewindMinWidthPx = 420.0F;
constexpr float kRewindMaxWidthPx = 860.0F;
constexpr float kRewindHeightEm = 5.0F;
constexpr float kHudFontHeightDiv = 50.0F;
constexpr float kHudMinFontPx = 11.0F;
constexpr float kHudPadEm = 0.6F;
constexpr float kOpacityScale = 100.0F;
constexpr float kGameAvoidTopFrac = 0.62F;
constexpr float kDetailedMaxWidthFrac = 0.6F;
constexpr float kInputFontEm = 0.9F;
constexpr float kInputBgAlpha = 0.9F;
constexpr ui::Color4 kWarn{0.96F, 0.66F, 0.26F, 1.0F};
constexpr ui::Color4 kLine{0.92F, 0.95F, 1.0F, 1.0F};
constexpr ui::Color4 kHudLabel{0.84F, 0.87F, 0.92F, 1.0F};
constexpr ui::Color4 kGraphOutline{0.0F, 0.0F, 0.0F, 0.85F};
constexpr ui::Color4 kGraphBg{0.0F, 0.0F, 0.0F, 0.45F};
constexpr ui::Color4 kHudBg{0.04F, 0.045F, 0.055F, 1.0F};

constexpr std::array<ui::Anchor, 4> kHudCorners = {
    ui::Anchor::TopLeft,
    ui::Anchor::TopRight,
    ui::Anchor::BottomLeft,
    ui::Anchor::BottomRight,
};

const theme::UiTheme& ResolveTheme(const HudScene& s) noexcept
{
    static const theme::UiTheme s_neutral = theme::MakeNeutralTheme();
    return s.ui_theme != nullptr ? *s.ui_theme : s_neutral;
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

constexpr float kDefaultHudFontPx = 12.0F;
constexpr float kDefaultHudPadPx = 7.0F;
constexpr float kDefaultHudAlpha = 0.6F;
constexpr std::size_t kHudGroupCount = 4U;
constexpr std::size_t kSystemGroupIdx = 3U;

struct Hud
{
    float fh = kDefaultHudFontPx;
    float pad = kDefaultHudPadPx;
    float alpha = kDefaultHudAlpha;
};

std::string SpeedText(bool ff, unsigned speed)
{
    if (!ff)
    {
        return "1x";
    }
    return speed == kUncappedFastForwardSpeed ? "Max" : std::format("{}x", speed);
}

std::string Fmt1(float v, const char* unit)
{
    return std::format("{:.1f} {}", v, unit);
}

std::string Fmt0(float v, const char* unit)
{
    return std::format("{:.0f} {}", v, unit);
}

void DrawHudChrome(const ui::Canvas& c, const Rect& r, const theme::UiTheme& ui_theme,
                   ui::Color4 fallback_bg, float alpha, float min_skin_alpha, float radius)
{
    if (ui_theme.HasSkin())
    {
        ui::DrawThemedPanel(c, r, ui_theme, std::max(alpha, min_skin_alpha), radius);
    }
    else
    {
        c.Fill(r, ui::Color(fallback_bg, alpha), radius);
    }
}

std::array<Group, kHudGroupCount> BuildGroups(const RuntimeMetrics& m, bool ff, unsigned ff_speed)
{
    const MetricsSummary& s = m.summary;
    const auto& a = m.audio;
    return {{
        {"Frame",
         {{"Rate", Fmt1(s.display_fps, "fps")},
          {"Frame time", Fmt1(s.avg_ms, "ms")},
          {"1% low", Fmt1(s.one_pct_low_fps, "fps")},
          {"Jitter", Fmt1(s.jitter_ms, "ms")},
          {"Simulation", Fmt1(s.sim_avg_ms, "ms")},
          {"Input->Step", Fmt1(s.input_step_avg_ms, "ms")},
          {"GPU", Fmt1(s.gpu_avg_ms, "ms")},
          {"Present", Fmt1(s.present_avg_ms, "ms")},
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
         {{"Buffer", Fmt0(a.ring_fill_ms, "ms")},
          {"Latency", Fmt0(a.total_latency_ms, "ms")},
          {"Underruns", std::to_string(a.underruns), a.underruns > 0U},
          {"Overruns", std::to_string(a.overflows), a.overflows > 0U},
          {"Voices", std::to_string(a.active_voices)},
          {"Sample rate", std::format("{} Hz", a.device_sample_rate)},
          {"SPU time", Fmt0(s.spu_avg_us, "us")}}},
        {"System",
         {{"CPU", Fmt1(m.process_cpu_pct, "%")},
          {"RAM", Fmt0(m.ram_used_mb, "MB")},
          {"VRAM", Fmt0(m.vram_used_mb, "MB")},
          {"Disc cache hits", Fmt1(m.cd_cache_hit_pct, "%")},
          {"Rewind buffer", Fmt1(m.rewind_used_mb, "MB")},
          {"Rewind history", Fmt0(m.rewind_seconds, "s")}}},
    }};
}

struct Column
{
    std::array<const Group*, 2> groups{};
    float label_w = 0.0F;
    float value_w = 0.0F;

    [[nodiscard]] float Width(float gap) const noexcept { return label_w + gap + value_w; }
};

struct Detailed
{
    std::array<Group, kHudGroupCount> groups;
    std::array<Column, 2> cols;
    float inner_w = 0.0F;
    float gap = 0.0F;
    float line = 0.0F;
    float graph_h = 0.0F;
    float width = 0.0F;
    float height = 0.0F;
};

Detailed MeasureDetailed(const ui::Canvas& c, const RuntimeMetrics& m, const Hud& h, bool ff,
                         unsigned ff_speed)
{
    Detailed d;
    d.groups = BuildGroups(m, ff, ff_speed);
    d.gap = h.fh * kDetailGapEm;
    d.line = h.fh * kDetailLineEm;
    d.cols[0].groups = {d.groups.data(), &d.groups[1]};
    d.cols[1].groups = {&d.groups[2], &d.groups[kSystemGroupIdx]};
    float cols_w = h.fh * kDetailColsBaseEm;
    float col_h = 0.0F;
    for (Column& col : d.cols)
    {
        float ch = 0.0F;
        for (const Group* g : col.groups)
        {
            const float gw = c.Measure(g->name, h.fh, true).x;
            col.label_w = std::max(col.label_w, gw);
            col.value_w = std::max(col.value_w, gw);
            for (const Cell& cell : g->cells)
            {
                col.label_w = std::max(col.label_w, c.Measure(cell.label, h.fh).x);
                col.value_w = std::max(col.value_w, c.Measure(cell.value, h.fh).x);
            }
            ch += d.line * (kGroupHeaderLines + static_cast<float>(g->cells.size()));
        }
        cols_w += col.Width(d.gap);
        col_h = std::max(col_h, ch);
    }
    const float third = c.Measure("Avg", h.fh).x + d.gap + c.Measure("99.9 ms", h.fh).x;
    d.inner_w = std::max(cols_w, kStatCols * third);
    d.graph_h = h.fh * kGraphHeightEm;
    d.width = d.inner_w + (h.pad * kDouble);
    d.height = (h.pad * kDouble) + d.graph_h + d.line + (h.fh * kDetailSectionGapEm) + col_h;
    return d;
}

void DrawCell(const ui::Canvas& c, const Hud& h, float x, float w_total, float y, const Cell& cell)
{
    const float vw = c.Measure(cell.value, h.fh).x;
    c.Text({x, y}, h.fh, ui::Color(kHudLabel), cell.label, false, true);
    c.Text({x + w_total - vw, y}, h.fh, ui::Color(cell.bad ? kWarn : theme::kTextPrimary),
           cell.value, false, true);
    c.Note(ui::ProbeKind::Label, cell.label, {x, y, x + c.Measure(cell.label, h.fh).x, y + h.fh});
    c.Note(ui::ProbeKind::Value, cell.label, {x + w_total - vw, y, x + w_total, y + h.fh});
}

void DrawGraph(const ui::Canvas& c, const Hud& h, const Rect& r, const RuntimeMetrics& m)
{
    c.Fill(r, ui::Color(kGraphBg, std::min(1.0F, h.alpha * (1.0F + kGraphAlphaBoost))),
           h.fh * kGraphRadiusEm);
    if (m.tracker == nullptr || m.tracker->Count() < 2U)
    {
        return;
    }
    const std::size_t n = std::min<std::size_t>(m.tracker->Count(), kGraphSamples);
    const std::size_t first = m.tracker->Count() - n;
    const float target_ms = m.TargetFrameMs();
    const float spike_ms = target_ms * kFrameSpikeFactor;
    float top = target_ms * kDouble;
    for (std::size_t i = 0U; i < n; ++i)
    {
        top = std::max(top, m.tracker->SampleAt(first + i).total_ms * kGraphHeadroom);
    }
    top = std::min(kGraphMaxMs, std::ceil(top / kGraphStepMs) * kGraphStepMs);
    const auto y_of = [&](float ms)
    { return r.y1 - (core::Clamp(ms / top, 0.0F, 1.0F) * (r.H() - kDouble)) - 1.0F; };
    const float ty = y_of(target_ms);
    c.Line({r.x0, ty}, {r.x1, ty}, ui::Color(kGraphOutline), 1.0F + kGraphOutlinePadPx);
    c.Line({r.x0, ty}, {r.x1, ty}, ui::Color(kHudLabel, kTargetLineAlpha), 1.0F);
    const std::string tl = std::format("{:.1f} ms", target_ms);
    const ui::Vec2 tsz = c.Measure(tl, h.fh * kTargetLabelEm);
    c.Text({r.x1 - tsz.x - kDouble, ty - tsz.y - 1.0F}, h.fh * kTargetLabelEm, ui::Color(kHudLabel),
           tl, false, true);
    c.Note(ui::ProbeKind::Label, "target",
           {r.x1 - tsz.x - kDouble, ty - tsz.y - 1.0F, r.x1 - kDouble, ty - 1.0F});
    const float dx = r.W() / static_cast<float>(kGraphSamples - 1);
    const float thick = std::max(1.0F, h.fh * kGraphLineThickEm);
    for (std::size_t i = 1U; i < n; ++i)
    {
        const float a = m.tracker->SampleAt(first + i - 1U).total_ms;
        const float b = m.tracker->SampleAt(first + i).total_ms;
        const float x1 = r.x1 - (static_cast<float>(n - 1U - i) * dx);
        const ui::Vec2 p0(x1 - dx, y_of(a));
        const ui::Vec2 p1(x1, y_of(b));
        c.Line(p0, p1, ui::Color(kGraphOutline), thick + kGraphOutlinePadPx);
        c.Line(p0, p1, ui::Color(std::max(a, b) > spike_ms ? kWarn : kLine), thick);
    }
}

void DrawDetailed(const ui::Canvas& c, const Hud& h, const Detailed& d, const Rect& r,
                  const RuntimeMetrics& m)
{
    c.Fill(r, ui::Color(kHudBg, h.alpha), h.fh * kHalf);
    c.Note(ui::ProbeKind::Region, "hud", r);
    const float x0 = r.x0 + h.pad;
    float y = r.y0 + h.pad;
    DrawGraph(c, h, {x0, y, x0 + d.inner_w, y + d.graph_h}, m);
    y += d.graph_h;
    const MetricsSummary& s = m.summary;
    const std::array<Cell, 3> stats = {{
        {"Min", Fmt1(s.min_ms, "ms")},
        {"Avg", Fmt1(s.avg_ms, "ms")},
        {"Max", Fmt1(s.max_ms, "ms"), s.max_ms > m.TargetFrameMs() * kFrameSpikeFactor},
    }};
    const float third = d.inner_w / kStatCols;
    for (std::size_t i = 0U; i < stats.size(); ++i)
    {
        const float pad = i == 0U ? 0.0F : (h.fh * kHalf);
        DrawCell(c, h, x0 + (static_cast<float>(i) * third) + pad, third - pad - (h.fh * kHalf),
                 y + (h.fh * kStatOffsetYEm), stats[i]);
    }
    y += d.line + (h.fh * kDetailSectionGapEm);
    float cx = x0 + h.fh;
    for (const Column& col : d.cols)
    {
        float cy = y;
        for (const Group* g : col.groups)
        {
            c.Text({cx, cy}, h.fh, ui::Color(theme::kAccent), g->name, true, true);
            c.Note(ui::ProbeKind::Label, g->name,
                   {cx, cy, cx + c.Measure(g->name, h.fh, true).x, cy + h.fh});
            cy += d.line * kGroupHeaderLines;
            for (const Cell& cell : g->cells)
            {
                DrawCell(c, h, cx, col.Width(d.gap), cy, cell);
                cy += d.line;
            }
        }
        cx += col.Width(d.gap) + (h.fh * kDouble);
    }
}

void DrawSimpleHud(const ui::Canvas& c, const RuntimeMetrics& m, const Hud& h, bool ff,
                   unsigned ff_speed, ui::Placer& placer, ui::Anchor anchor, float margin,
                   std::span<const Rect> avoid, const theme::UiTheme& ui_theme)
{
    constexpr float kSimpleSkinMinAlpha = 0.85F;
    const float gap = h.fh * kSimpleGapEm;
    std::vector<Cell> parts = {
        {"", Fmt0(m.summary.display_fps, "fps")},
        {"", Fmt1(m.summary.avg_ms, "ms")},
    };
    if (ff)
    {
        parts.push_back({"", SpeedText(true, ff_speed)});
    }
    if (m.warn_audio || m.warn_frames || m.warn_rewind)
    {
        const char* non_audio_warn = m.warn_frames ? "frames" : "rewind full";
        const char* warn = m.warn_audio ? "audio" : non_audio_warn;
        parts.push_back({"", std::string("! ") + warn, true});
    }
    float width = (h.pad * kDouble) - gap;
    for (const Cell& p : parts)
    {
        width += c.Measure(p.value, h.fh, true).x + gap;
    }
    const Rect r =
        placer.Place(anchor, {width, (h.fh * kLineBoxEm) + (h.pad * kDouble)}, margin, avoid);
    if (r.Empty())
    {
        return;
    }
    DrawHudChrome(c, r, ui_theme, kHudBg, h.alpha, kSimpleSkinMinAlpha, h.fh * kHalf);
    c.Note(ui::ProbeKind::Region, "hud", r);
    float x = r.x0 + h.pad;
    for (const Cell& p : parts)
    {
        const float w = c.Measure(p.value, h.fh, true).x;
        c.Text({x, r.y0 + h.pad}, h.fh, ui::Color(p.bad ? kWarn : ui_theme.text_primary), p.value,
               true, true);
        c.Note(ui::ProbeKind::Value, p.value,
               {x, r.y0 + h.pad, x + w, r.y0 + h.pad + (h.fh * kLineBoxEm)});
        x += w + gap;
    }
}

float Fade(const OsdToast& t) noexcept
{
    const float out = core::Clamp(t.remaining_sec / kToastFadeSec, 0.0F, 1.0F);
    const float in =
        core::Clamp((t.total_sec - t.remaining_sec) / (kToastFadeSec * kHalf), 0.0F, 1.0F);
    return std::min(in, out);
}

void DrawToastSection(const ui::Canvas& c, const HudScene& s, ui::Placer& placer, float f,
                      float pad, float margin)
{
    struct Line
    {
        std::string text;
        ui::Color4 accent;
        float alpha;
    };

    std::vector<Line> lines;
    float w = 0.0F;
    float total_h = 0.0F;
    const float row_h = (f * kLineBoxEm) + (pad * kDouble);
    for (const OsdToast& t : s.toasts)
    {
        if (const float a = Fade(t); a > 0.0F)
        {
            std::string fit = c.Fit(t.text, f, (c.Frame().size.x * kHalf) - (pad * kDouble));
            w = std::max(w, c.Measure(fit, f).x + (pad * kDouble));
            total_h += row_h + (pad * kHalf);
            lines.push_back({std::move(fit), t.accent, a});
        }
    }
    if (lines.empty())
    {
        return;
    }
    const Rect r =
        placer.Place(ui::Anchor::BottomLeft, {w, std::max(0.0F, total_h - (pad * kHalf))}, margin);
    if (r.Empty())
    {
        return;
    }
    const theme::UiTheme& ui_theme = ResolveTheme(s);
    c.Note(ui::ProbeKind::Region, "toasts", r);
    float y = r.y1;
    for (const Line& line : std::views::reverse(lines))
    {
        const Rect box{r.x0, y - row_h, r.x0 + c.Measure(line.text, f).x + (pad * kDouble), y};
        DrawHudChrome(c, box, ui_theme, ui_theme.rail, line.alpha * kToastBgAlpha, 0.0F,
                      f * kSmallRadiusEm);
        c.Fill({box.x0, box.y0, box.x0 + c.Px(kToastAccentBarPx), box.y1},
               ui::Color(line.accent, line.alpha), f * kSmallRadiusEm);
        c.Text({box.x0 + pad, box.y0 + pad}, f, ui::Color(ui_theme.text_primary, line.alpha),
               line.text);
        c.Note(ui::ProbeKind::Label, "toast",
               {box.x0 + pad, box.y0 + pad, box.x1 - pad, box.y1 - pad});
        y = box.y0 - (pad * kHalf);
    }
}

void DrawRewindTrack(const ui::Canvas& c, RewindBarViewData& d, const Rect& track, float f,
                     const ui::InputState& in)
{
    const std::size_t max_idx = d.frame_count > 0U ? d.frame_count - 1U : 0U;
    const float t =
        max_idx > 0U ? static_cast<float>(d.cursor) / static_cast<float>(max_idx) : 1.0F;
    const float tx = track.x0 + (track.W() * t);
    c.Fill(track, ui::Color(theme::kBorder), track.H() * kHalf);
    c.Fill({track.x0, track.y0, tx, track.y1}, ui::Color(theme::kAccent), track.H() * kHalf);
    c.CircleFilled({tx, (track.y0 + track.y1) * kHalf}, track.H() * kRewindThumbScale,
                   ui::Color(theme::kTextPrimary));
    if (in.mouse_left_clicked &&
        Rect{track.x0, track.y0 - f, track.x1, track.y1 + f}.Contains(in.mouse_pos) && max_idx > 0U)
    {
        const float u = core::Clamp((in.mouse_pos.x - track.x0) / track.W(), 0.0F, 1.0F);
        d.cursor = static_cast<std::size_t>(std::lround(u * static_cast<float>(max_idx)));
        d.changed = true;
    }
}

float DrawRewindButtons(const ui::Canvas& c, RewindBarViewData& d, float x0, float y0, float f,
                        const ui::InputState& in)
{
    static constexpr std::array<const char*, 2> kLabels = {"Resume here", "Cancel"};
    float bx = x0;
    for (std::size_t i = 0U; i < kLabels.size(); ++i)
    {
        const float bw = c.Measure(kLabels[i], f, true).x + (f * kRewindBtnPadXTotalEm);
        const Rect b{bx, y0, bx + bw, y0 + (f * kDouble)};
        const bool hot = b.Contains(in.mouse_pos);
        c.Fill(b, ui::Color(hot ? theme::kCardActive : theme::kCard), f * kSmallRadiusEm);
        c.Border(b, ui::Color(i == 0U ? theme::kAccent : theme::kBorder), 1.0F, f * kSmallRadiusEm);
        const float px = f * kRewindBtnPadXEm;
        const float py = f * kHalf;
        c.Text({b.x0 + px, b.y0 + py}, f, ui::Color(theme::kTextPrimary), kLabels[i], true);
        c.Note(ui::ProbeKind::Label, kLabels[i], {b.x0 + px, b.y0 + py, b.x1 - px, b.y1 - py});
        if (in.mouse_left_clicked && hot)
        {
            (i == 0U ? d.confirm : d.cancel) = true;
        }
        bx = b.x1 + (f * kRewindBtnGapEm);
    }
    return bx;
}

void DrawRewindBar(const ui::Canvas& c, const HudScene& s, const Rect& r, float f, float pad)
{
    RewindBarViewData& d = *s.rewind;
    const theme::UiTheme& ui_theme = ResolveTheme(s);
    ui::DrawThemedPanel(c, r, ui_theme, kRewindBgAlpha, f * kCardRadiusEm);
    c.Note(ui::ProbeKind::Region, "rewind", r);
    c.Text({r.x0 + pad, r.y0 + pad}, f, ui::Color(ui_theme.accent), "Rewind", true);
    c.Note(ui::ProbeKind::Label, "rewind-title",
           {r.x0 + pad, r.y0 + pad, r.x0 + pad + c.Measure("Rewind", f, true).x, r.y0 + pad + f});
    const std::string meta =
        std::format("-{:.1f} s of {:.1f} s", d.offset_seconds, d.buffered_seconds);
    const float mw = c.Measure(meta, f).x;
    c.Text({r.x1 - pad - mw, r.y0 + pad}, f, ui::Color(ui_theme.text_primary), meta);
    c.Note(ui::ProbeKind::Value, "rewind-meta",
           {r.x1 - pad - mw, r.y0 + pad, r.x1 - pad, r.y0 + pad + f});
    const float ty = r.y0 + pad + (f * kRewindTrackYEm);
    const Rect track{r.x0 + pad, ty, r.x1 - pad, ty + (f * kRewindTrackHEm)};
    const ui::InputState in = c.Input();
    DrawRewindTrack(c, d, track, f, in);
    const float by = track.y1 + f;
    const float bx = DrawRewindButtons(c, d, r.x0 + pad, by, f, in);
    ui::DrawHints(c, {bx + f, by, r.x1 - pad, by + (f * kDouble)}, f * kHintFontEm,
                  ui::kRewindHints, *s.bindings, s.device, true, &ui_theme);
}

void DrawPauseBanner(const ui::Canvas& c, const HudScene& s, ui::Placer& placer, float f, float pad,
                     float margin)
{
    const theme::UiTheme& ui_theme = ResolveTheme(s);
    const ui::Vec2 lsz = ui::MeasureUiText(c, "PAUSED", f, ui_theme, true);
    const Rect probe =
        ui::DrawHints(c, {0.0F, 0.0F, c.Frame().size.x, f * kDouble}, f * kHintFontEm,
                      ui::kPauseHints, *s.bindings, s.device, false, &ui_theme);
    const float w = (pad * kDouble) + lsz.x + (probe.W() > 0.0F ? f + probe.W() : 0.0F);
    const Rect r = placer.Place(ui::Anchor::TopCenter,
                                {w, std::max(lsz.y, probe.H()) + (pad * kDouble)}, margin);
    if (r.Empty())
    {
        return;
    }
    if (ui_theme.HasGameStyle())
    {
        ui::DrawGameSubBox(c, r, ui_theme, kBannerBgAlpha, false, true);
    }
    else if (ui_theme.HasSkin())
    {
        ui::DrawThemedPanel(c, r, ui_theme, kBannerBgAlpha, f * kHalf);
    }
    else
    {
        c.Fill(r, ui::Color(ui_theme.rail, kBannerBgAlpha), f * kHalf);
        c.Border(r, ui::Color(ui_theme.accent), 1.0F, f * kHalf);
    }
    const float ly = r.y0 + ((r.H() - lsz.y) * kHalf);
    ui::DrawUiText(c, {r.x0 + pad, ly}, f, ui_theme.accent, 1.0F, "PAUSED", ui_theme, true);
    c.Note(ui::ProbeKind::Region, "banner", r);
    c.Note(ui::ProbeKind::Label, "paused", {r.x0 + pad, ly, r.x0 + pad + lsz.x, ly + lsz.y});
    ui::DrawHints(c, {r.x0 + pad + lsz.x + f, r.y0, r.x1 - pad, r.y1}, f * kHintFontEm,
                  ui::kPauseHints, *s.bindings, s.device, true, &ui_theme);
}

bool TryDrawDetailedHud(const ui::Canvas& c, const HudScene& s, const Hud& h, ui::Placer& placer,
                        ui::Anchor anchor, float margin, std::span<const Rect> avoid,
                        const theme::UiTheme& ui_theme)
{
    constexpr float kDetailedSkinMinAlpha = 0.88F;
    if (s.level <= kHudSimple)
    {
        return false;
    }
    const ui::UiFrame& fr = c.Frame();
    const Detailed d = MeasureDetailed(c, *s.metrics, h, s.fast_forward, s.ff_speed);
    if (d.width > fr.size.x * kDetailedMaxWidthFrac || d.height > fr.size.y - (margin * kDouble))
    {
        return false;
    }
    const Rect r = placer.Place(anchor, {d.width, d.height}, margin, avoid);
    if (r.Empty())
    {
        return false;
    }
    if (ui_theme.HasSkin())
    {
        ui::DrawThemedPanel(c, r, ui_theme, std::max(h.alpha, kDetailedSkinMinAlpha), h.fh * kHalf);
    }
    DrawDetailed(c, h, d, r, *s.metrics);
    return true;
}

void DrawMetricsHud(const ui::Canvas& c, const HudScene& s, ui::Placer& placer, float margin)
{
    const ui::UiFrame& fr = c.Frame();
    const float fh = std::max(fr.size.y / kHudFontHeightDiv, kHudMinFontPx * fr.dpi);
    const Hud h{fh, fh * kHudPadEm,
                core::Clamp(static_cast<float>(s.opacity) / kOpacityScale, 0.0F, 1.0F)};
    const ui::Anchor anchor = kHudCorners[static_cast<std::size_t>(core::Clamp(s.corner, 0, 3))];
    const float zone_y = fr.game.y0 + (fr.game.H() * kGameAvoidTopFrac);
    const std::array<Rect, 1> zone = {Rect{fr.game.x0, zone_y, fr.game.x1, fr.game.y1}};
    const std::span<const Rect> avoid =
        s.corner >= 2 && !fr.game.Empty() ? std::span<const Rect>(zone) : std::span<const Rect>();
    const theme::UiTheme& ui_theme = ResolveTheme(s);
    if (TryDrawDetailedHud(c, s, h, placer, anchor, margin, avoid, ui_theme))
    {
        return;
    }
    DrawSimpleHud(c, *s.metrics, h, s.fast_forward, s.ff_speed, placer, anchor, margin, avoid,
                  ui_theme);
}

ui::Chip InputDisplayChip(const PadChipSpec& spec, bool on, const theme::UiTheme& ui_theme)
{
    ui::Chip chip = ui::PadChip(ui::Device::PlayStation, spec.token);
    const bool face = spec.token == PadToken::South || spec.token == PadToken::East ||
                      spec.token == PadToken::West || spec.token == PadToken::North;
    if (!on)
    {
        chip.color = ui::Color(ui_theme.text_muted);
    }
    else if (!face)
    {
        chip.color = ui::Color(ui_theme.accent);
    }
    return chip;
}

void DrawInputDisplay(const ui::Canvas& c, const HudScene& s, ui::Placer& placer, float f,
                      float pad, float margin)
{
    const float fs = f * kInputFontEm;
    const float gap = fs * kHalf;
    const theme::UiTheme& ui_theme = ResolveTheme(s);
    const auto specs = PadInputChips();
    float w = pad * kDouble;
    for (const PadChipSpec& spec : specs)
    {
        const ui::Chip chip = InputDisplayChip(spec, false, ui_theme);
        w += ui::ChipsWidth(c, std::span<const ui::Chip>(&chip, 1U), fs) + gap;
    }
    const Rect r = placer.Place(ui::Anchor::BottomRight,
                                {w - gap + pad, (fs * kLineBoxEm) + (pad * kDouble)}, margin);
    if (r.Empty())
    {
        return;
    }
    ui::DrawThemedPanel(c, r, ui_theme, kInputBgAlpha, fs * kHalf);
    c.Note(ui::ProbeKind::Region, "input", r);
    float x = r.x0 + pad;
    for (const PadChipSpec& spec : specs)
    {
        const bool on = (s.pad_mask & spec.bit) != 0U;
        const ui::Chip chip = InputDisplayChip(spec, on, ui_theme);
        const std::span<const ui::Chip> one(&chip, 1U);
        const float cw = ui::ChipsWidth(c, one, fs);
        (void)ui::DrawChips(c, {x, r.y0 + pad}, fs, one);
        c.Note(ui::ProbeKind::Label, spec.label, {x, r.y0 + pad, x + cw, r.y1 - pad});
        x += cw + gap;
    }
}

}

void DrawHudScene(const ui::Canvas& c, const HudScene& s)
{
    const ui::UiFrame& fr = c.Frame();
    const float margin = c.Px(kHudMarginPx);
    ui::Placer placer(fr.Window(), c.Px(kPlacerGapPx));
    const float f = c.Px(kBaseFontPx);
    const float pad = f * kBasePadEm;
    if (s.banner)
    {
        DrawPauseBanner(c, s, placer, f, pad, margin);
    }
    if (s.rewind != nullptr)
    {
        const float w = std::min(fr.size.x - (margin * kDouble),
                                 core::Clamp(fr.size.x * kRewindWidthFrac, c.Px(kRewindMinWidthPx),
                                             c.Px(kRewindMaxWidthPx)));
        if (const Rect r = placer.Place(ui::Anchor::BottomCenter,
                                        {w, (pad * kDouble) + (f * kRewindHeightEm)}, margin);
            !r.Empty())
        {
            DrawRewindBar(c, s, r, f, pad);
        }
    }
    if (s.level > 0 && s.metrics != nullptr)
    {
        DrawMetricsHud(c, s, placer, margin);
    }
    if (s.input_display)
    {
        DrawInputDisplay(c, s, placer, f, pad, margin);
    }
    if (!s.toasts.empty())
    {
        DrawToastSection(c, s, placer, f, pad, margin);
    }
}

}
