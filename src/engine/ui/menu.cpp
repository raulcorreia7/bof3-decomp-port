#include "engine/ui/menu.h"

#include "engine/keybindings.h"
#include "engine/ui/canvas.h"
#include "engine/ui/prompts.h"
#include "engine/ui/theme.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <functional>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace engine::ui
{
namespace
{
constexpr float kFont = 16.0F;
constexpr float kRowH = 2.5F;
constexpr float kHeaderH = 1.9F;
constexpr float kArrowW = 1.6F;
constexpr float kSliderFrac = 0.34F;
constexpr float kHalf = 0.5F;
constexpr float kDouble = 2.0F;
constexpr float kPanelMarginPx = 14.0F;
constexpr float kPanelPadPx = 12.0F;
constexpr float kPanelMaxWidthPx = 1000.0F;
constexpr float kFocusBorderPx = 2.5F;
constexpr float kWheelScrollRows = 3.0F;
constexpr float kFooterHeightFrac = 1.8F;
constexpr float kRailPadFrac = 2.4F;
constexpr float kTitleHeightFrac = 2.2F;
constexpr float kTabStepFrac = 2.6F;
constexpr float kTabHeightFrac = 2.4F;
constexpr float kRowInnerPadFrac = 0.8F;
constexpr float kTrackTopFrac = 0.4F;
constexpr float kTrackBottomFrac = 0.6F;
constexpr float kDialogMaxWidthFrac = 0.8F;
constexpr float kDialogWidthFontMult = 30.0F;
constexpr float kDialogPadXFrac = 2.0F;
constexpr float kDialogLineHeightFrac = 1.4F;
constexpr float kDialogChromeHeightFrac = 5.6F;
constexpr float kDialogBtnGapFrac = 3.0F;
constexpr float kDialogBtnOffsetFrac = 3.4F;
constexpr float kDialogBtnHeightFrac = 2.4F;
constexpr float kRadiusFrac = 0.5F;
constexpr float kScrimAlpha = 0.55F;
constexpr float kDialogScrimAlpha = 0.6F;
constexpr float kTitleOffsetXFrac = 0.4F;
constexpr float kTitleOffsetYFrac = 0.3F;
constexpr float kTabTextOffsetXFrac = 0.8F;
constexpr float kHeaderFontScale = 0.85F;
constexpr float kChipFontScale = 0.8F;
constexpr float kChipOffsetYFrac = 0.52F;
constexpr float kArrowSizeFrac = 0.28F;
constexpr float kFooterFontScale = 0.9F;

Rect Clip(const Rect& r, const Rect& to)
{
    return {std::max(r.x0, to.x0), std::max(r.y0, to.y0), std::min(r.x1, to.x1),
            std::min(r.y1, to.y1)};
}

float RowHeight(const Row& r, float f)
{
    return r.kind == Row::Kind::Header ? kHeaderH * f : kRowH * f;
}

int FirstFocusable(const Tab& t)
{
    for (std::size_t i = 0; i < t.rows.size(); ++i)
    {
        if (t.rows[i].Focusable())
        {
            return static_cast<int>(i);
        }
    }
    return 0;
}

int Step(const Tab& t, int from, int dir)
{
    for (int i = from + dir; i >= 0 && std::cmp_less(i, t.rows.size()); i += dir)
    {
        if (t.rows[static_cast<std::size_t>(i)].Focusable())
        {
            return i;
        }
    }
    return from;
}

float ValueTextWidth(const Canvas& c, const Row& r, float f)
{
    float w = 0.0F;
    if (r.kind == Row::Kind::Action)
    {
        return r.detail ? c.Measure(r.detail(), f).x : 0.0F;
    }
    if (r.options.empty())
    {
        for (const int v : {r.min, r.max})
        {
            w = std::max(w, c.Measure(r.ValueText(v), f).x);
        }
        return w;
    }
    for (const std::string& o : r.options)
    {
        w = std::max(w, c.Measure(o, f).x);
    }
    return w;
}

std::vector<std::string> Wrap(const Canvas& c, const std::string& text, float f, float max_w)
{
    std::vector<std::string> lines;
    std::istringstream words(text);
    std::string word;
    std::string line;
    while (words >> word)
    {
        std::string next = line;
        if (!next.empty())
        {
            next += ' ';
        }
        next += word;
        if (!line.empty() && c.Measure(next, f).x > max_w)
        {
            lines.push_back(line);
            line = word;
        }
        else
        {
            line = std::move(next);
        }
    }
    if (!line.empty())
    {
        lines.push_back(line);
    }
    return lines;
}

void ApplyValue(Row& r, int v)
{
    r.set(std::clamp(v, r.min, r.max));
}

Result Activate(Row& r, MenuState& st)
{
    if (r.kind == Row::Kind::Value)
    {
        if (r.slider)
        {
            return Result::None;
        }
        const int cur = r.get();
        ApplyValue(r, cur >= r.max ? r.min : cur + r.step);
        return Result::Changed;
    }
    if (r.run)
    {
        if (!r.confirm.empty())
        {
            st.dialog = true;
            st.dialog_btn = 0;
            st.dialog_text = r.confirm;
            st.dialog_run = r.run;
            return Result::None;
        }
        r.run();
        return Result::Changed;
    }
    return Result::None;
}

Result Adjust(Row& r, int dir)
{
    if (r.kind != Row::Kind::Value)
    {
        return Result::None;
    }
    const int cur = r.get();
    const int next = std::clamp(cur + (dir * r.step), r.min, r.max);
    if (next == cur)
    {
        return Result::None;
    }
    r.set(next);
    return Result::Changed;
}

void SwitchTab(MenuState& st, const Model& model, int to)
{
    st.tab = std::clamp(to, 0, static_cast<int>(kMenuTabCount) - 1);
    const auto t = static_cast<std::size_t>(st.tab);
    st.focus[t] = std::clamp(st.focus[t], 0, static_cast<int>(model[t].rows.size()) - 1);
    if (!model[t].rows[static_cast<std::size_t>(st.focus[t])].Focusable())
    {
        st.focus[t] = FirstFocusable(model[t]);
    }
}

void KeepFocusVisible(const Layout& lay, const Model& model, MenuState& st)
{
    const auto t = static_cast<std::size_t>(st.tab);
    float y = 0.0F;
    for (int i = 0; i < st.focus[t]; ++i)
    {
        y += RowHeight(model[t].rows[static_cast<std::size_t>(i)], lay.font);
    }
    const float h = RowHeight(model[t].rows[static_cast<std::size_t>(st.focus[t])], lay.font);
    if (y < st.scroll[t])
    {
        st.scroll[t] = st.focus[t] == FirstFocusable(model[t]) ? 0.0F : y;
    }
    else if (y + h > st.scroll[t] + lay.list.H())
    {
        st.scroll[t] = y + h - lay.list.H();
    }
}

bool HasNav(NavMask fired, NavKey k)
{
    return (fired & Bit(k)) != 0U;
}

int NavDelta(NavMask fired, NavKey neg, NavKey pos)
{
    if (HasNav(fired, pos))
    {
        return 1;
    }
    if (HasNav(fired, neg))
    {
        return -1;
    }
    return 0;
}

Result NavigateDialog(MenuState& st, NavMask fired)
{
    if (HasNav(fired, NavKey::Left) || HasNav(fired, NavKey::Right))
    {
        st.dialog_btn = HasNav(fired, NavKey::Right) ? 1 : 0;
    }
    if (HasNav(fired, NavKey::Back))
    {
        st.dialog = false;
        return Result::None;
    }
    if (HasNav(fired, NavKey::Confirm))
    {
        st.dialog = false;
        if (st.dialog_btn == 1 && st.dialog_run)
        {
            st.dialog_run();
            return Result::Changed;
        }
    }
    return Result::None;
}

Result NavigateTabs(Model& model, MenuState& st, NavMask fired)
{
    const int dir = NavDelta(fired, NavKey::Up, NavKey::Down);
    if (dir != 0)
    {
        SwitchTab(st, model, st.tab + dir);
    }
    if (HasNav(fired, NavKey::Right) || HasNav(fired, NavKey::Confirm))
    {
        st.in_tabs = false;
    }
    return HasNav(fired, NavKey::Back) ? Result::Close : Result::None;
}

Result NavigateRows(Model& model, MenuState& st, NavMask fired)
{
    Tab& tab = model[static_cast<std::size_t>(st.tab)];
    int& focus = st.focus[static_cast<std::size_t>(st.tab)];
    const int v_dir = NavDelta(fired, NavKey::Up, NavKey::Down);
    if (v_dir != 0)
    {
        focus = Step(tab, focus, v_dir);
    }
    Row& row = tab.rows[static_cast<std::size_t>(focus)];
    Result res = Result::None;
    const int h_dir = NavDelta(fired, NavKey::Left, NavKey::Right);
    if (h_dir != 0)
    {
        if (row.kind == Row::Kind::Value)
        {
            res = Adjust(row, h_dir);
        }
        else if (h_dir < 0)
        {
            st.in_tabs = true;
        }
    }
    if (HasNav(fired, NavKey::Confirm))
    {
        res = Activate(row, st);
    }
    if (HasNav(fired, NavKey::Back))
    {
        st.in_tabs = true;
    }
    return res;
}

Result Navigate(Model& model, MenuState& st, NavMask fired)
{
    if (st.dialog)
    {
        return NavigateDialog(st, fired);
    }
    const int tab_dir = NavDelta(fired, NavKey::TabPrev, NavKey::TabNext);
    if (tab_dir != 0)
    {
        SwitchTab(st, model, st.tab + tab_dir);
        return Result::None;
    }
    if (st.in_tabs)
    {
        return NavigateTabs(model, st, fired);
    }
    return NavigateRows(model, st, fired);
}

Result HandleDialogMouse(const Layout& lay, Model& model, MenuState& st, const Mouse& m)
{
    if (!m.clicked)
    {
        return Result::None;
    }
    for (int i = 0; i < 2; ++i)
    {
        if (lay.dialog_btn[static_cast<std::size_t>(i)].Contains(m.pos))
        {
            st.dialog_btn = i;
            return Navigate(model, st, Bit(NavKey::Confirm));
        }
    }
    return Result::None;
}

Result ClickSlider(Row& row, const Rect& track, float x)
{
    const float t = std::clamp((x - track.x0) / track.W(), 0.0F, 1.0F);
    const int steps = (row.max - row.min) / row.step;
    const int v =
        row.min + (static_cast<int>(std::lround(t * static_cast<float>(steps))) * row.step);
    if (v == row.get())
    {
        return Result::None;
    }
    row.set(v);
    return Result::Changed;
}

Result ClickRow(Row& row, const RowBox& b, MenuState& st, ImVec2 pos)
{
    if (row.kind == Row::Kind::Value)
    {
        if (b.arrow_l.Contains(pos))
        {
            return Adjust(row, -1);
        }
        if (b.arrow_r.Contains(pos))
        {
            return Adjust(row, 1);
        }
        if (row.slider && !b.track.Empty())
        {
            return ClickSlider(row, b.track, pos.x);
        }
    }
    return Activate(row, st);
}

Result HandleRowsMouse(const Layout& lay, Model& model, MenuState& st, const Mouse& m, bool moved)
{
    Tab& tab = model[static_cast<std::size_t>(st.tab)];
    for (const RowBox& b : lay.rows)
    {
        if (!b.row.Contains(m.pos) || (!moved && !m.clicked))
        {
            continue;
        }
        st.in_tabs = false;
        st.focus[static_cast<std::size_t>(st.tab)] = b.index;
        if (!m.clicked)
        {
            return Result::None;
        }
        return ClickRow(tab.rows[static_cast<std::size_t>(b.index)], b, st, m.pos);
    }
    return Result::None;
}

Result HandleMouse(const Layout& lay, Model& model, MenuState& st, const Mouse& m)
{
    const bool moved = m.pos.x != st.last_mouse.x || m.pos.y != st.last_mouse.y;
    st.last_mouse = m.pos;
    if (st.dialog)
    {
        return HandleDialogMouse(lay, model, st, m);
    }
    if (m.clicked)
    {
        for (std::size_t i = 0; i < kMenuTabCount; ++i)
        {
            if (lay.tabs[i].Contains(m.pos))
            {
                SwitchTab(st, model, static_cast<int>(i));
                st.in_tabs = true;
                return Result::None;
            }
        }
    }
    if (lay.list.Contains(m.pos) && m.wheel != 0.0F)
    {
        auto& scroll = st.scroll[static_cast<std::size_t>(st.tab)];
        scroll = std::clamp(scroll - (m.wheel * lay.font * kWheelScrollRows), 0.0F,
                            std::max(0.0F, lay.content_h - lay.list.H()));
    }
    return HandleRowsMouse(lay, model, st, m, moved);
}

void LayoutPanels(const Canvas& c, const Model& model, Layout& lay)
{
    const UiFrame& fr = c.Frame();
    const float f = c.Px(kFont);
    lay.font = f;
    const float m = c.Px(kPanelMarginPx);
    const float pad = c.Px(kPanelPadPx);
    const float maxw = c.Px(kPanelMaxWidthPx);
    const float pw = std::min(fr.size.x - (kDouble * m), maxw);
    const float px0 = (fr.size.x - pw) * kHalf;
    lay.panel = {px0, m, px0 + pw, fr.size.y - m};
    lay.footer = {lay.panel.x0 + pad, lay.panel.y1 - pad - (f * kFooterHeightFrac),
                  lay.panel.x1 - pad, lay.panel.y1 - pad};
    float rail_w = 0.0F;
    for (const Tab& t : model)
    {
        rail_w = std::max(rail_w, c.Measure(t.name, f, true).x);
    }
    rail_w += f * kRailPadFrac;
    const float top = lay.panel.y0 + pad;
    const float bottom = lay.footer.y0 - pad;
    lay.rail = {lay.panel.x0 + pad, top, lay.panel.x0 + pad + rail_w, bottom};
    lay.list = {lay.rail.x1 + pad, top, lay.panel.x1 - pad, bottom};
    const float title_h = f * kTitleHeightFrac;
    for (std::size_t i = 0; i < kMenuTabCount; ++i)
    {
        const float y = lay.rail.y0 + title_h + (static_cast<float>(i) * f * kTabStepFrac);
        lay.tabs[i] = {lay.rail.x0, y, lay.rail.x1, y + (f * kTabHeightFrac)};
    }
}

RowBox BuildRowBox(const Canvas& c, const Layout& lay, const Row& r, int index, const Rect& full)
{
    const float f = lay.font;
    const float inner = f * kRowInnerPadFrac;
    RowBox b;
    b.index = index;
    b.row = Clip(full, lay.list);
    if (r.kind == Row::Kind::Header)
    {
        return b;
    }
    const float text_w = ValueTextWidth(c, r, f);
    const float vx1 = full.x1 - inner;
    Rect value{};
    if (r.kind == Row::Kind::Value)
    {
        const float aw = f * kArrowW;
        const float vw = text_w + (kDouble * aw);
        value = {vx1 - vw, full.y0, vx1, full.y1};
        b.arrow_l = {value.x0, full.y0, value.x0 + aw, full.y1};
        b.arrow_r = {value.x1 - aw, full.y0, value.x1, full.y1};
        if (r.slider)
        {
            const float h = full.H();
            const float tw = lay.list.W() * kSliderFrac;
            b.track = {value.x0 - f - tw, full.y0 + (h * kTrackTopFrac), value.x0 - f,
                       full.y0 + (h * kTrackBottomFrac)};
        }
    }
    else
    {
        value = {vx1 - text_w, full.y0, vx1, full.y1};
    }
    const float lim = (b.track.Empty() ? value.x0 : b.track.x0) - f;
    b.value = value;
    b.label = {full.x0 + inner, full.y0, std::min(lim, full.x0 + inner + c.Measure(r.label, f).x),
               full.y1};
    return b;
}

void LayoutRows(const Canvas& c, const Tab& tab, float scroll, Layout& lay)
{
    float y = lay.list.y0 - scroll;
    lay.content_h = 0.0F;
    for (std::size_t i = 0; i < tab.rows.size(); ++i)
    {
        const Row& r = tab.rows[i];
        const float h = RowHeight(r, lay.font);
        lay.content_h += h;
        const Rect full{lay.list.x0, y, lay.list.x1, y + h};
        y += h;
        if (full.Overlaps(lay.list))
        {
            lay.rows.push_back(BuildRowBox(c, lay, r, static_cast<int>(i), full));
        }
    }
}

void LayoutDialog(const Canvas& c, const MenuState& st, Layout& lay)
{
    const float f = lay.font;
    const float dw = std::min(lay.panel.W() * kDialogMaxWidthFrac, f * kDialogWidthFontMult);
    lay.dialog_lines = Wrap(c, st.dialog_text, f, dw - (f * kDialogPadXFrac));
    const float dh = (static_cast<float>(lay.dialog_lines.size()) * f * kDialogLineHeightFrac) +
                     (f * kDialogChromeHeightFrac);
    const ImVec2 mid((lay.panel.x0 + lay.panel.x1) * kHalf, (lay.panel.y0 + lay.panel.y1) * kHalf);
    lay.dialog = {mid.x - (dw * kHalf), mid.y - (dh * kHalf), mid.x + (dw * kHalf),
                  mid.y + (dh * kHalf)};
    const float bw = (dw - (f * kDialogBtnGapFrac)) * kHalf;
    const float by = lay.dialog.y1 - (f * kDialogBtnOffsetFrac);
    const float bh = f * kDialogBtnHeightFrac;
    lay.dialog_btn[0] = {lay.dialog.x0 + f, by, lay.dialog.x0 + f + bw, by + bh};
    lay.dialog_btn[1] = {lay.dialog.x1 - f - bw, by, lay.dialog.x1 - f, by + bh};
}

struct DrawCtx
{
    const Canvas& canvas;
    float font;
    float radius;
    float alpha;

    [[nodiscard]] ImU32 Col(ImVec4 v) const { return Color(v, alpha); }

    [[nodiscard]] float CenterTextY(float cy, std::string_view s) const
    {
        return cy - (canvas.Measure(s, font).y * kHalf);
    }
};

void DrawTabs(const DrawCtx& ctx, const Layout& lay, const Model& model, const MenuState& st,
              std::string_view title)
{
    const float f = ctx.font;
    ctx.canvas.Text(
        ImVec2(lay.rail.x0 + (f * kTitleOffsetXFrac), lay.rail.y0 + (f * kTitleOffsetYFrac)), f,
        ctx.Col(theme::kTextSecondary), ctx.canvas.Fit(title, f, lay.rail.W()), true);
    const float text_off = f * kTabTextOffsetXFrac;
    for (std::size_t i = 0; i < kMenuTabCount; ++i)
    {
        const bool active = std::cmp_equal(i, st.tab);
        const Rect& r = lay.tabs[i];
        if (active)
        {
            ctx.canvas.Fill(r, ctx.Col(theme::kCardActive), ctx.radius);
            ctx.canvas.Border(r, ctx.Col(st.in_tabs ? theme::kAccent : theme::kBorder),
                              st.in_tabs ? ctx.canvas.Px(kFocusBorderPx) : 1.0F, ctx.radius);
        }
        const ImVec2 t = ctx.canvas.Measure(model[i].name, f, true);
        ctx.canvas.Text(ImVec2(r.x0 + text_off, r.y0 + ((r.H() - t.y) * kHalf)), f,
                        ctx.Col(active ? theme::kTextPrimary : theme::kTextSecondary),
                        model[i].name, true);
        ctx.canvas.Note(ProbeKind::Label, "tab",
                        Rect{r.x0 + text_off, r.y0, r.x0 + text_off + t.x, r.y1});
    }
}

void DrawHeaderRow(const DrawCtx& ctx, const RowBox& b, const Row& r, float cy)
{
    const float f = ctx.font;
    const float text_x = b.row.x0 + (f * kRowInnerPadFrac);
    const float header_font = f * kHeaderFontScale;
    ctx.canvas.Text(ImVec2(text_x, ctx.CenterTextY(cy, r.label)), header_font,
                    ctx.Col(theme::kAccent), r.label, true);
    ctx.canvas.Note(
        ProbeKind::Label, "header",
        Rect{text_x, b.row.y0, text_x + ctx.canvas.Measure(r.label, header_font).x, b.row.y1});
    ctx.canvas.Dl()->AddLine(ImVec2(b.row.x0, b.row.y1 - 1.0F), ImVec2(b.row.x1, b.row.y1 - 1.0F),
                             ctx.Col(theme::kBorder));
}

void DrawValueArrow(const DrawCtx& ctx, const Rect& area, float dir, NavKey key, bool at_edge,
                    bool focused, Device device, float cy)
{
    const float f = ctx.font;
    if (focused && !at_edge)
    {
        const float chip_font = f * kChipFontScale;
        const auto chips = NavChips(key, device);
        const float cw = ChipsWidth(ctx.canvas, chips, chip_font);
        if (cw <= area.W())
        {
            DrawChips(ctx.canvas,
                      ImVec2(area.x0 + ((area.W() - cw) * kHalf), cy - (f * kChipOffsetYFrac)),
                      chip_font, chips);
            return;
        }
    }
    const ImU32 ac = ctx.Col(at_edge ? theme::kTextMuted : theme::kAccent);
    const float cx = (area.x0 + area.x1) * kHalf;
    const float s = f * kArrowSizeFrac;
    ctx.canvas.Dl()->AddTriangleFilled(ImVec2(cx + (dir * s), cy), ImVec2(cx - (dir * s), cy - s),
                                       ImVec2(cx - (dir * s), cy + s), ac);
}

void DrawValueArrows(const DrawCtx& ctx, const RowBox& b, const Row& r, int value, bool focused,
                     Device device, float cy)
{
    DrawValueArrow(ctx, b.arrow_l, -1.0F, NavKey::Left, value <= r.min, focused, device, cy);
    DrawValueArrow(ctx, b.arrow_r, 1.0F, NavKey::Right, value >= r.max, focused, device, cy);
}

void DrawSlider(const DrawCtx& ctx, const Rect& track, const Row& r, int value)
{
    const float t =
        static_cast<float>(value - r.min) / static_cast<float>(std::max(1, r.max - r.min));
    const float track_radius = track.H() * kHalf;
    ctx.canvas.Fill(track, ctx.Col(theme::kBorder), track_radius);
    ctx.canvas.Fill(Rect{track.x0, track.y0, track.x0 + (track.W() * t), track.y1},
                    ctx.Col(theme::kAccent), track_radius);
}

void DrawValueRow(const DrawCtx& ctx, const RowBox& b, const Row& r, bool focused, Device device,
                  float cy)
{
    const int v = r.get();
    const std::string vt = r.ValueText(v);
    const float tw = ctx.canvas.Measure(vt, ctx.font).x;
    const float mid = (b.arrow_l.x1 + b.arrow_r.x0) * kHalf;
    ctx.canvas.Text(ImVec2(mid - (tw * kHalf), ctx.CenterTextY(cy, vt)), ctx.font,
                    ctx.Col(theme::kTextPrimary), vt, true);
    ctx.canvas.Note(ProbeKind::Value, r.label, b.value);
    DrawValueArrows(ctx, b, r, v, focused, device, cy);
    if (r.slider && !b.track.Empty())
    {
        DrawSlider(ctx, b.track, r, v);
    }
}

void DrawRows(const DrawCtx& ctx, const Layout& lay, const Tab& tab, const MenuState& st,
              Device device)
{
    ctx.canvas.Dl()->PushClipRect(lay.list.Min(), lay.list.Max(), true);
    const int focused_index = st.focus[static_cast<std::size_t>(st.tab)];
    for (const RowBox& b : lay.rows)
    {
        const Row& r = tab.rows[static_cast<std::size_t>(b.index)];
        const float cy = (b.row.y0 + b.row.y1) * kHalf;
        if (r.kind == Row::Kind::Header)
        {
            DrawHeaderRow(ctx, b, r, cy);
            continue;
        }
        const bool focused = !st.in_tabs && b.index == focused_index;
        if (focused)
        {
            ctx.canvas.Fill(b.row.Inset(1.0F), ctx.Col(theme::kAccentTint), ctx.radius);
            ctx.canvas.Border(b.row.Inset(1.0F), ctx.Col(theme::kAccent),
                              ctx.canvas.Px(kFocusBorderPx), ctx.radius);
        }
        const std::string label = ctx.canvas.Fit(r.label, ctx.font, b.label.W());
        ctx.canvas.Text(ImVec2(b.label.x0, ctx.CenterTextY(cy, label)), ctx.font,
                        ctx.Col(theme::kTextPrimary), label);
        ctx.canvas.Note(ProbeKind::Label, r.label, b.label);
        if (r.kind == Row::Kind::Action)
        {
            if (r.detail)
            {
                const std::string d = r.detail();
                ctx.canvas.Text(ImVec2(b.value.x0, ctx.CenterTextY(cy, d)), ctx.font,
                                ctx.Col(theme::kTextSecondary), d);
                ctx.canvas.Note(ProbeKind::Value, r.label, b.value);
            }
            continue;
        }
        DrawValueRow(ctx, b, r, focused, device, cy);
    }
    ctx.canvas.Dl()->PopClipRect();
}

void DrawDialog(const DrawCtx& ctx, const Layout& lay, const MenuState& st)
{
    const float f = ctx.font;
    ctx.canvas.Fill(lay.panel, ctx.Col(ImVec4(0.0F, 0.0F, 0.0F, kDialogScrimAlpha)), ctx.radius);
    ctx.canvas.Fill(lay.dialog, ctx.Col(theme::kRail), ctx.radius);
    ctx.canvas.Border(lay.dialog, ctx.Col(theme::kAccent), 1.0F, ctx.radius);
    ctx.canvas.Note(ProbeKind::Region, "dialog", lay.dialog);
    float y = lay.dialog.y0 + f;
    for (const std::string& line : lay.dialog_lines)
    {
        ctx.canvas.Text(ImVec2(lay.dialog.x0 + f, y), f, ctx.Col(theme::kTextPrimary), line);
        y += f * kDialogLineHeightFrac;
    }
    static constexpr std::array<const char*, 2> kButtons = {"Cancel", "Confirm"};
    for (int i = 0; i < 2; ++i)
    {
        const Rect& r = lay.dialog_btn[static_cast<std::size_t>(i)];
        const bool sel = st.dialog_btn == i;
        ctx.canvas.Fill(r, ctx.Col(sel ? theme::kCardActive : theme::kCard), ctx.radius);
        ctx.canvas.Border(r, ctx.Col(sel ? theme::kAccent : theme::kBorder),
                          sel ? ctx.canvas.Px(kFocusBorderPx) : 1.0F, ctx.radius);
        const ImVec2 t = ctx.canvas.Measure(kButtons[static_cast<std::size_t>(i)], f, true);
        ctx.canvas.Text(ImVec2(r.x0 + ((r.W() - t.x) * kHalf), r.y0 + ((r.H() - t.y) * kHalf)), f,
                        ctx.Col(i == 1 ? theme::kDanger : theme::kTextPrimary),
                        kButtons[static_cast<std::size_t>(i)], true);
    }
}
}

std::string Row::ValueText(int v) const
{
    if (!options.empty())
    {
        return options[static_cast<std::size_t>(
            std::clamp(v - min, 0, static_cast<int>(options.size()) - 1))];
    }
    return fmt ? fmt(v) : std::to_string(v);
}

Layout ComputeLayout(const Canvas& c, const Model& model, const MenuState& st)
{
    Layout lay;
    LayoutPanels(c, model, lay);
    const auto ti = static_cast<std::size_t>(st.tab);
    LayoutRows(c, model[ti], st.scroll[ti], lay);
    if (st.dialog)
    {
        LayoutDialog(c, st, lay);
    }
    return lay;
}

Result Update(const Canvas& c, Model& model, MenuState& st, NavMask fired, const Mouse& mouse)
{
    SwitchTab(st, model, st.tab);
    const Layout lay = ComputeLayout(c, model, st);
    Result res = HandleMouse(lay, model, st, mouse);
    const Result nav = Navigate(model, st, fired);
    if (nav != Result::None)
    {
        res = nav;
    }
    if (fired != 0U)
    {
        KeepFocusVisible(ComputeLayout(c, model, st), model, st);
    }
    const auto ti = static_cast<std::size_t>(st.tab);
    st.scroll[ti] = std::clamp(st.scroll[ti], 0.0F, std::max(0.0F, lay.content_h - lay.list.H()));
    return res;
}

void Draw(const Canvas& c, const Model& model, const MenuState& st, Device device,
          const Keybindings& bindings, float alpha, std::string_view title)
{
    const Layout lay = ComputeLayout(c, model, st);
    const DrawCtx ctx{c, lay.font, lay.font * kRadiusFrac, alpha};
    c.Fill(c.Frame().Window(), ctx.Col(ImVec4(0.0F, 0.0F, 0.0F, kScrimAlpha)));
    c.Fill(lay.panel, ctx.Col(theme::kBackdrop), ctx.radius);
    c.Border(lay.panel, ctx.Col(theme::kBorder), 1.0F, ctx.radius);
    c.Note(ProbeKind::Region, "menu", lay.panel);
    DrawTabs(ctx, lay, model, st, title);
    DrawRows(ctx, lay, model[static_cast<std::size_t>(st.tab)], st, device);
    DrawHints(c, lay.footer, lay.font * kFooterFontScale, kMenuHints, bindings, device);
    c.Note(ProbeKind::Region, "menu-footer", lay.footer);
    if (st.dialog)
    {
        DrawDialog(ctx, lay, st);
    }
}

Row Toggle(std::string label, bool& value)
{
    return Choice(
        std::move(label), {"Off", "On"}, [&value] { return value ? 1 : 0; },
        [&value](int v) { value = v != 0; });
}

Row Choice(std::string label, std::vector<std::string> options, std::function<int()> get,
           std::function<void(int)> set)
{
    Row r;
    r.kind = Row::Kind::Value;
    r.label = std::move(label);
    r.max = static_cast<int>(options.size()) - 1;
    r.options = std::move(options);
    r.get = std::move(get);
    r.set = std::move(set);
    return r;
}

Row Slider(std::string label, int min, int max, int step, std::string unit,
           std::function<int()> get, std::function<void(int)> set)
{
    Row r;
    r.kind = Row::Kind::Value;
    r.label = std::move(label);
    r.min = min;
    r.max = max;
    r.step = step;
    r.slider = true;
    r.get = std::move(get);
    r.set = std::move(set);
    r.fmt = [unit = std::move(unit)](int v) { return std::to_string(v) + unit; };
    return r;
}

Row Action(std::string label, std::function<void()> run, std::function<std::string()> detail,
           std::string confirm)
{
    Row r;
    r.label = std::move(label);
    r.run = std::move(run);
    r.detail = std::move(detail);
    r.confirm = std::move(confirm);
    return r;
}

Row Header(std::string label)
{
    Row r;
    r.kind = Row::Kind::Header;
    r.label = std::move(label);
    return r;
}

}
