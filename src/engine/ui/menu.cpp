#include "engine/ui/menu.h"

#include "engine/keybindings.h"
#include "engine/ui/canvas.h"
#include "engine/ui/prompts.h"
#include "engine/ui_theme.h"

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
    for (int i = from + dir; i >= 0 && i < static_cast<int>(t.rows.size()); i += dir)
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
        const std::string next = line.empty() ? word : line + " " + word;
        if (!line.empty() && c.Measure(next, f).x > max_w)
        {
            lines.push_back(line);
            line = word;
        }
        else
        {
            line = next;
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

Result Navigate(Model& model, MenuState& st, NavMask fired)
{
    Result res = Result::None;
    const auto has = [fired](NavKey k) { return (fired & Bit(k)) != 0U; };
    if (st.dialog)
    {
        if (has(NavKey::Left) || has(NavKey::Right))
        {
            st.dialog_btn = has(NavKey::Right) ? 1 : 0;
        }
        if (has(NavKey::Back))
        {
            st.dialog = false;
        }
        else if (has(NavKey::Confirm))
        {
            st.dialog = false;
            if (st.dialog_btn == 1 && st.dialog_run)
            {
                st.dialog_run();
                res = Result::Changed;
            }
        }
        return res;
    }
    if (has(NavKey::TabPrev) || has(NavKey::TabNext))
    {
        SwitchTab(st, model, st.tab + (has(NavKey::TabNext) ? 1 : -1));
        return res;
    }
    Tab& tab = model[static_cast<std::size_t>(st.tab)];
    int& focus = st.focus[static_cast<std::size_t>(st.tab)];
    if (st.in_tabs)
    {
        if (has(NavKey::Up) || has(NavKey::Down))
        {
            SwitchTab(st, model, st.tab + (has(NavKey::Down) ? 1 : -1));
        }
        if (has(NavKey::Right) || has(NavKey::Confirm))
        {
            st.in_tabs = false;
        }
        return has(NavKey::Back) ? Result::Close : res;
    }
    if (has(NavKey::Up) || has(NavKey::Down))
    {
        focus = Step(tab, focus, has(NavKey::Down) ? 1 : -1);
    }
    Row& row = tab.rows[static_cast<std::size_t>(focus)];
    if (has(NavKey::Left) || has(NavKey::Right))
    {
        if (row.kind == Row::Kind::Value)
        {
            res = Adjust(row, has(NavKey::Right) ? 1 : -1);
        }
        else if (has(NavKey::Left))
        {
            st.in_tabs = true;
        }
    }
    if (has(NavKey::Confirm))
    {
        res = Activate(row, st);
    }
    if (has(NavKey::Back))
    {
        st.in_tabs = true;
    }
    return res;
}

Result HandleMouse(const Layout& lay, Model& model, MenuState& st, const Mouse& m)
{
    const bool moved = m.pos.x != st.last_mouse.x || m.pos.y != st.last_mouse.y;
    st.last_mouse = m.pos;
    if (st.dialog)
    {
        for (int i = 0; i < 2; ++i)
        {
            if (m.clicked && lay.dialog_btn[static_cast<std::size_t>(i)].Contains(m.pos))
            {
                st.dialog_btn = i;
                return Navigate(model, st, Bit(NavKey::Confirm));
            }
        }
        return Result::None;
    }
    for (std::size_t i = 0; i < kMenuTabCount; ++i)
    {
        if (m.clicked && lay.tabs[i].Contains(m.pos))
        {
            SwitchTab(st, model, static_cast<int>(i));
            st.in_tabs = true;
            return Result::None;
        }
    }
    if (lay.list.Contains(m.pos) && m.wheel != 0.0F)
    {
        auto& scroll = st.scroll[static_cast<std::size_t>(st.tab)];
        scroll = std::clamp(scroll - (m.wheel * lay.font * 3.0F), 0.0F,
                            std::max(0.0F, lay.content_h - lay.list.H()));
    }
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
        Row& row = tab.rows[static_cast<std::size_t>(b.index)];
        if (row.kind == Row::Kind::Value && b.arrow_l.Contains(m.pos))
        {
            return Adjust(row, -1);
        }
        if (row.kind == Row::Kind::Value && b.arrow_r.Contains(m.pos))
        {
            return Adjust(row, 1);
        }
        if (row.kind == Row::Kind::Value && row.slider && !b.track.Empty())
        {
            const float t = std::clamp((m.pos.x - b.track.x0) / b.track.W(), 0.0F, 1.0F);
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
        return Activate(row, st);
    }
    return Result::None;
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
    const UiFrame& fr = c.Frame();
    Layout lay;
    const float f = c.Px(kFont);
    lay.font = f;
    const float m = c.Px(14.0F);
    const float pad = c.Px(12.0F);
    const float maxw = c.Px(1000.0F);
    const float pw = std::min(fr.size.x - (2.0F * m), maxw);
    const float px0 = (fr.size.x - pw) * 0.5F;
    lay.panel = {px0, m, px0 + pw, fr.size.y - m};
    lay.footer = {lay.panel.x0 + pad, lay.panel.y1 - pad - (f * 1.8F), lay.panel.x1 - pad,
                  lay.panel.y1 - pad};
    float rail_w = 0.0F;
    for (const Tab& t : model)
    {
        rail_w = std::max(rail_w, c.Measure(t.name, f, true).x);
    }
    rail_w += f * 2.4F;
    const float top = lay.panel.y0 + pad;
    const float bottom = lay.footer.y0 - pad;
    lay.rail = {lay.panel.x0 + pad, top, lay.panel.x0 + pad + rail_w, bottom};
    lay.list = {lay.rail.x1 + pad, top, lay.panel.x1 - pad, bottom};
    const float title_h = f * 2.2F;
    for (std::size_t i = 0; i < kMenuTabCount; ++i)
    {
        const float y = lay.rail.y0 + title_h + (static_cast<float>(i) * f * 2.6F);
        lay.tabs[i] = {lay.rail.x0, y, lay.rail.x1, y + (f * 2.4F)};
    }
    const auto ti = static_cast<std::size_t>(st.tab);
    const Tab& tab = model[ti];
    float y = lay.list.y0 - st.scroll[ti];
    lay.content_h = 0.0F;
    const float inner = f * 0.8F;
    for (std::size_t i = 0; i < tab.rows.size(); ++i)
    {
        const Row& r = tab.rows[i];
        const float h = RowHeight(r, f);
        lay.content_h += h;
        const Rect full{lay.list.x0, y, lay.list.x1, y + h};
        y += h;
        if (!full.Overlaps(lay.list))
        {
            continue;
        }
        RowBox b;
        b.index = static_cast<int>(i);
        b.row = Clip(full, lay.list);
        if (r.kind != Row::Kind::Header)
        {
            const float text_w = ValueTextWidth(c, r, f);
            float vx1 = full.x1 - inner;
            Rect value{};
            if (r.kind == Row::Kind::Value)
            {
                const float aw = f * kArrowW;
                const float vw = text_w + (2.0F * aw);
                value = {vx1 - vw, full.y0, vx1, full.y1};
                b.arrow_l = {value.x0, full.y0, value.x0 + aw, full.y1};
                b.arrow_r = {value.x1 - aw, full.y0, value.x1, full.y1};
                if (r.slider)
                {
                    const float tw = lay.list.W() * kSliderFrac;
                    b.track = {value.x0 - f - tw, full.y0 + (h * 0.4F), value.x0 - f,
                               full.y0 + (h * 0.6F)};
                }
            }
            else
            {
                value = {vx1 - text_w, full.y0, vx1, full.y1};
            }
            const float lim = (b.track.Empty() ? value.x0 : b.track.x0) - f;
            b.value = value;
            b.label = {full.x0 + inner, full.y0,
                       std::min(lim, full.x0 + inner + c.Measure(r.label, f).x), full.y1};
        }
        lay.rows.push_back(b);
    }
    if (st.dialog)
    {
        const float dw = std::min(lay.panel.W() * 0.8F, f * 30.0F);
        lay.dialog_lines = Wrap(c, st.dialog_text, f, dw - (f * 2.0F));
        const float dh = (static_cast<float>(lay.dialog_lines.size()) * f * 1.4F) + (f * 5.6F);
        const ImVec2 mid((lay.panel.x0 + lay.panel.x1) * 0.5F,
                         (lay.panel.y0 + lay.panel.y1) * 0.5F);
        lay.dialog = {mid.x - (dw * 0.5F), mid.y - (dh * 0.5F), mid.x + (dw * 0.5F),
                      mid.y + (dh * 0.5F)};
        const float bw = (dw - (f * 3.0F)) * 0.5F;
        const float by = lay.dialog.y1 - (f * 3.4F);
        lay.dialog_btn[0] = {lay.dialog.x0 + f, by, lay.dialog.x0 + f + bw, by + (f * 2.4F)};
        lay.dialog_btn[1] = {lay.dialog.x1 - f - bw, by, lay.dialog.x1 - f, by + (f * 2.4F)};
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
    const float f = lay.font;
    const float rd = f * 0.5F;
    const auto col = [alpha](ImVec4 v) { return Color(v, alpha); };
    c.Fill(c.Frame().Window(), col(ImVec4(0.0F, 0.0F, 0.0F, 0.55F)));
    c.Fill(lay.panel, col(theme::kBackdrop), rd);
    c.Border(lay.panel, col(theme::kBorder), 1.0F, rd);
    c.Note(ProbeKind::Region, "menu", lay.panel);
    c.Text(ImVec2(lay.rail.x0 + (f * 0.4F), lay.rail.y0 + (f * 0.3F)), f,
           col(theme::kTextSecondary), c.Fit(title, f, lay.rail.W()), true);
    for (std::size_t i = 0; i < kMenuTabCount; ++i)
    {
        const bool active = static_cast<int>(i) == st.tab;
        const Rect& r = lay.tabs[i];
        if (active)
        {
            c.Fill(r, col(theme::kCardActive), rd);
            c.Border(r, col(st.in_tabs ? theme::kAccent : theme::kBorder),
                     st.in_tabs ? c.Px(2.5F) : 1.0F, rd);
        }
        const ImVec2 t = c.Measure(model[i].name, f, true);
        c.Text(ImVec2(r.x0 + (f * 0.8F), r.y0 + ((r.H() - t.y) * 0.5F)), f,
               col(active ? theme::kTextPrimary : theme::kTextSecondary), model[i].name, true);
        c.Note(ProbeKind::Label, "tab",
               Rect{r.x0 + (f * 0.8F), r.y0, r.x0 + (f * 0.8F) + t.x, r.y1});
    }
    const Tab& tab = model[static_cast<std::size_t>(st.tab)];
    c.Dl()->PushClipRect(lay.list.Min(), lay.list.Max(), true);
    for (const RowBox& b : lay.rows)
    {
        const Row& r = tab.rows[static_cast<std::size_t>(b.index)];
        const bool focused = !st.in_tabs && b.index == st.focus[static_cast<std::size_t>(st.tab)];
        const float cy = (b.row.y0 + b.row.y1) * 0.5F;
        const auto text_y = [&](std::string_view s) { return cy - (c.Measure(s, f).y * 0.5F); };
        if (r.kind == Row::Kind::Header)
        {
            c.Text(ImVec2(b.row.x0 + (f * 0.8F), text_y(r.label)), f * 0.85F, col(theme::kAccent),
                   r.label, true);
            c.Note(ProbeKind::Label, "header",
                   Rect{b.row.x0 + (f * 0.8F), b.row.y0,
                        b.row.x0 + (f * 0.8F) + c.Measure(r.label, f * 0.85F).x, b.row.y1});
            c.Dl()->AddLine(ImVec2(b.row.x0, b.row.y1 - 1.0F), ImVec2(b.row.x1, b.row.y1 - 1.0F),
                            col(theme::kBorder));
            continue;
        }
        if (focused)
        {
            c.Fill(b.row.Inset(1.0F), col(theme::kAccentTint), rd);
            c.Border(b.row.Inset(1.0F), col(theme::kAccent), c.Px(2.5F), rd);
        }
        const std::string label = c.Fit(r.label, f, b.label.W());
        c.Text(ImVec2(b.label.x0, text_y(label)), f, col(theme::kTextPrimary), label);
        c.Note(ProbeKind::Label, r.label, b.label);
        if (r.kind == Row::Kind::Action)
        {
            if (r.detail)
            {
                const std::string d = r.detail();
                c.Text(ImVec2(b.value.x0, text_y(d)), f, col(theme::kTextSecondary), d);
                c.Note(ProbeKind::Value, r.label, b.value);
            }
            continue;
        }
        const int v = r.get();
        const std::string vt = r.ValueText(v);
        const float tw = c.Measure(vt, f).x;
        const float mid = (b.arrow_l.x1 + b.arrow_r.x0) * 0.5F;
        c.Text(ImVec2(mid - (tw * 0.5F), text_y(vt)), f, col(theme::kTextPrimary), vt, true);
        c.Note(ProbeKind::Value, r.label, b.value);
        for (const float dir : {-1.0F, 1.0F})
        {
            const Rect& a = dir < 0.0F ? b.arrow_l : b.arrow_r;
            const bool at_edge = dir < 0.0F ? v <= r.min : v >= r.max;
            const ImU32 ac = col(at_edge ? theme::kTextMuted : theme::kAccent);
            if (focused && !at_edge)
            {
                auto chips = NavChips(dir < 0.0F ? NavKey::Left : NavKey::Right, device);
                const float cw = ChipsWidth(c, chips, f * 0.8F);
                if (cw <= a.W())
                {
                    DrawChips(c, ImVec2(a.x0 + ((a.W() - cw) * 0.5F), cy - (f * 0.52F)), f * 0.8F,
                              chips);
                    continue;
                }
            }
            const float cx = (a.x0 + a.x1) * 0.5F;
            const float s = f * 0.28F;
            c.Dl()->AddTriangleFilled(ImVec2(cx + (dir * s), cy), ImVec2(cx - (dir * s), cy - s),
                                      ImVec2(cx - (dir * s), cy + s), ac);
        }
        if (r.slider && !b.track.Empty())
        {
            const float t =
                static_cast<float>(v - r.min) / static_cast<float>(std::max(1, r.max - r.min));
            c.Fill(b.track, col(theme::kBorder), b.track.H() * 0.5F);
            c.Fill(Rect{b.track.x0, b.track.y0, b.track.x0 + (b.track.W() * t), b.track.y1},
                   col(theme::kAccent), b.track.H() * 0.5F);
        }
    }
    c.Dl()->PopClipRect();
    DrawHints(c, lay.footer, f * 0.9F, kMenuHints, bindings, device);
    c.Note(ProbeKind::Region, "menu-footer", lay.footer);
    if (st.dialog)
    {
        c.Fill(lay.panel, col(ImVec4(0.0F, 0.0F, 0.0F, 0.6F)), rd);
        c.Fill(lay.dialog, col(theme::kRail), rd);
        c.Border(lay.dialog, col(theme::kAccent), 1.0F, rd);
        c.Note(ProbeKind::Region, "dialog", lay.dialog);
        float y = lay.dialog.y0 + f;
        for (const std::string& line : lay.dialog_lines)
        {
            c.Text(ImVec2(lay.dialog.x0 + f, y), f, col(theme::kTextPrimary), line);
            y += f * 1.4F;
        }
        static constexpr std::array<const char*, 2> kButtons = {"Cancel", "Confirm"};
        for (int i = 0; i < 2; ++i)
        {
            const Rect& r = lay.dialog_btn[static_cast<std::size_t>(i)];
            const bool sel = st.dialog_btn == i;
            c.Fill(r, col(sel ? theme::kCardActive : theme::kCard), rd);
            c.Border(r, col(sel ? theme::kAccent : theme::kBorder), sel ? c.Px(2.5F) : 1.0F, rd);
            const ImVec2 t = c.Measure(kButtons[static_cast<std::size_t>(i)], f, true);
            c.Text(ImVec2(r.x0 + ((r.W() - t.x) * 0.5F), r.y0 + ((r.H() - t.y) * 0.5F)), f,
                   col(i == 1 ? theme::kDanger : theme::kTextPrimary),
                   kButtons[static_cast<std::size_t>(i)], true);
        }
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
