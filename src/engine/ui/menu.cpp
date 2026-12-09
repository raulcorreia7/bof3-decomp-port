#include "engine/ui/menu.h"

#include "engine/keybindings.h"
#include "engine/ui/backend.h"
#include "engine/ui/canvas.h"
#include "engine/ui/prompts.h"
#include "engine/ui/theme.h"
#include "engine/ui/widgets.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <functional>
#include <span>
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
constexpr float kRowH = 2.4F;
constexpr float kHeaderH = 1.85F;
constexpr float kArrowW = 1.5F;
constexpr float kSliderFrac = 0.30F;
constexpr float kHalf = 0.5F;
constexpr float kDouble = 2.0F;
constexpr float kPanelMarginPx = 14.0F;
constexpr float kPanelPadPx = 14.0F;
constexpr float kPanelMaxWidthPx = 1040.0F;
constexpr float kFocusBorderPx = 2.5F;
constexpr float kWheelScrollRows = 3.0F;
constexpr float kFooterHeightFrac = 1.7F;
constexpr float kHelpHeightFrac = 1.55F;
constexpr float kRailPadFrac = 2.4F;
constexpr float kTitleHeightFrac = 2.2F;
constexpr float kTabStepFrac = 2.5F;
constexpr float kTabHeightFrac = 2.3F;
constexpr float kRowInnerPadFrac = 0.8F;
constexpr float kCursorInsetFrac = 2.45F;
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
constexpr float kRadiusFrac = 0.45F;
constexpr float kScrimAlpha = 0.55F;
constexpr float kDialogScrimAlpha = 0.6F;
constexpr float kTitleOffsetXFrac = 0.4F;
constexpr float kTitleOffsetYFrac = 0.3F;
constexpr float kTabTextOffsetXFrac = 0.8F;
constexpr float kHeaderFontScale = 0.85F;
constexpr float kBadgeFontScale = 0.72F;
constexpr float kHelpFontScale = 0.86F;
constexpr float kFooterFontScale = 0.88F;
constexpr float kSaveBarHeightFrac = 2.1F;
constexpr float kSaveGridGapFrac = 0.6F;
constexpr float kSaveThumbRatio = 0.58F;
constexpr std::size_t kSaveActionCount = 3U;

constexpr std::array<const char*, kSaveActionCount> kSaveActionNames = {"Load", "Save", "Delete"};
constexpr std::array<const char*, kSaveActionCount> kSaveActionHelps = {
    "Load the selected save state slot.",
    "Overwrite the selected save state slot with the current game.",
    "Delete the selected save state slot (asks for confirmation).",
};

Rect ClipRect(const Rect& r, const Rect& to)
{
    return {std::max(r.x0, to.x0), std::max(r.y0, to.y0), std::min(r.x1, to.x1),
            std::min(r.y1, to.y1)};
}

float RowHeight(const Row& r, float f)
{
    return r.kind == Row::Kind::Header ? kHeaderH * f : kRowH * f;
}

int FirstFocusable(std::span<const Row> rows)
{
    for (std::size_t i = 0U; i < rows.size(); ++i)
    {
        if (rows[i].Focusable())
        {
            return static_cast<int>(i);
        }
    }
    return 0;
}

int StepFocusable(std::span<const Row> rows, int from, int dir)
{
    for (int i = from + dir; i >= 0 && std::cmp_less(i, rows.size()); i += dir)
    {
        if (rows[static_cast<std::size_t>(i)].Focusable())
        {
            return i;
        }
    }
    return from;
}

std::span<const Row> ActiveRowSpan(const Model& model, const MenuState& st)
{
    if (st.sub_view != SubViewKind::None && st.sub_view != SubViewKind::SaveStates)
    {
        return model.sub_rows;
    }
    const int tab = std::clamp(st.tab, 0, std::max(1, model.tab_count) - 1);
    return model[static_cast<std::size_t>(tab)].rows;
}

std::vector<Row>& ActiveRowVec(Model& model, const MenuState& st)
{
    if (st.sub_view != SubViewKind::None && st.sub_view != SubViewKind::SaveStates)
    {
        return model.sub_rows;
    }
    const int tab = std::clamp(st.tab, 0, std::max(1, model.tab_count) - 1);
    return model[static_cast<std::size_t>(tab)].rows;
}

int& ActiveFocusRef(MenuState& st)
{
    if (st.sub_view != SubViewKind::None)
    {
        return st.sub_focus;
    }
    return st.focus[static_cast<std::size_t>(st.tab)];
}

float& ActiveScrollRef(MenuState& st)
{
    if (st.sub_view != SubViewKind::None)
    {
        return st.sub_scroll;
    }
    return st.scroll[static_cast<std::size_t>(st.tab)];
}

float ValueTextWidth(const Canvas& c, const Row& r, float f)
{
    if (r.kind == Row::Kind::Action || r.kind == Row::Kind::SubView)
    {
        const float dw = r.detail ? c.Measure(r.detail(), f).x : 0.0F;
        return r.kind == Row::Kind::SubView ? dw + (f * kArrowW) : dw;
    }
    if (r.kind == Row::Kind::Expander)
    {
        return f * kArrowW;
    }
    float w = 0.0F;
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

std::vector<std::string> WrapText(const Canvas& c, const std::string& text, float f, float max_w)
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

Result ActivateRow(Row& r, MenuState& st)
{
    if (r.kind == Row::Kind::Value)
    {
        if (r.slider || !r.get || !r.set)
        {
            return Result::None;
        }
        const int cur = r.get();
        r.set(cur >= r.max ? r.min : std::clamp(cur + r.step, r.min, r.max));
        return Result::Changed;
    }
    if (!r.run)
    {
        return Result::None;
    }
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

Result AdjustRow(Row& r, int dir)
{
    if (r.kind != Row::Kind::Value || !r.get || !r.set)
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

void ClampFocus(MenuState& st, const Model& model)
{
    const int max_tab = std::max(1, std::min(model.tab_count, static_cast<int>(kMaxMenuTabs))) - 1;
    st.tab = std::clamp(st.tab, 0, max_tab);
    if (st.sub_view == SubViewKind::SaveStates)
    {
        st.sub_focus = std::clamp(st.sub_focus, 0, static_cast<int>(kSaveGridSlots) - 1);
        st.save_action = std::clamp(st.save_action, 0, static_cast<int>(kSaveActionCount) - 1);
        return;
    }
    const std::span<const Row> rows = ActiveRowSpan(model, st);
    if (rows.empty())
    {
        ActiveFocusRef(st) = 0;
        return;
    }
    int& focus = ActiveFocusRef(st);
    focus = std::clamp(focus, 0, static_cast<int>(rows.size()) - 1);
    if (!rows[static_cast<std::size_t>(focus)].Focusable())
    {
        focus = FirstFocusable(rows);
    }
}

void SwitchTab(MenuState& st, const Model& model, int to)
{
    const int max_tab = std::max(1, std::min(model.tab_count, static_cast<int>(kMaxMenuTabs))) - 1;
    st.tab = std::clamp(to, 0, max_tab);
    ClampFocus(st, model);
}

void KeepFocusVisible(const Layout& lay, const Model& model, MenuState& st)
{
    if (st.sub_view == SubViewKind::SaveStates)
    {
        return;
    }
    const std::span<const Row> rows = ActiveRowSpan(model, st);
    if (rows.empty())
    {
        return;
    }
    const int focus = ActiveFocusRef(st);
    float& scroll = ActiveScrollRef(st);
    float y = 0.0F;
    for (int i = 0; i < focus; ++i)
    {
        y += RowHeight(rows[static_cast<std::size_t>(i)], lay.font);
    }
    const float h = RowHeight(rows[static_cast<std::size_t>(focus)], lay.font);
    if (y < scroll)
    {
        scroll = focus == FirstFocusable(rows) ? 0.0F : y;
    }
    else if (y + h > scroll + lay.list.H())
    {
        scroll = y + h - lay.list.H();
    }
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

Result RunSaveGridAction(const Model& model, MenuState& st)
{
    if (!model.save_grid_run)
    {
        return Result::None;
    }
    const int slot = st.sub_focus + 1;
    const int act = st.save_action;
    if (act == 2)
    {
        st.dialog = true;
        st.dialog_btn = 0;
        st.dialog_text = "Delete Save State Slot " + std::to_string(slot) + "?";
        st.dialog_run = [fn = model.save_grid_run, slot]() { fn(slot, 2); };
        return Result::None;
    }
    model.save_grid_run(slot, act);
    return Result::Changed;
}

Result NavigateSaveGrid(const Model& model, MenuState& st, NavMask fired)
{
    const int col = st.sub_focus % static_cast<int>(kSaveGridCols);
    const int row = st.sub_focus / static_cast<int>(kSaveGridCols);
    const int next_col = std::clamp(col + NavDelta(fired, NavKey::Left, NavKey::Right), 0,
                                    static_cast<int>(kSaveGridCols) - 1);
    const int next_row = std::clamp(row + NavDelta(fired, NavKey::Up, NavKey::Down), 0,
                                    static_cast<int>(kSaveGridRows) - 1);
    st.sub_focus = (next_row * static_cast<int>(kSaveGridCols)) + next_col;
    const int act_dir = NavDelta(fired, NavKey::TabPrev, NavKey::TabNext);
    if (act_dir != 0)
    {
        st.save_action =
            std::clamp(st.save_action + act_dir, 0, static_cast<int>(kSaveActionCount) - 1);
    }
    if (HasNav(fired, NavKey::Back))
    {
        st.sub_view = SubViewKind::None;
        return Result::None;
    }
    if (HasNav(fired, NavKey::Confirm))
    {
        return RunSaveGridAction(model, st);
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

Result HandleBackAction(MenuState& st)
{
    if (st.sub_view != SubViewKind::None)
    {
        st.sub_view = SubViewKind::None;
        return Result::None;
    }
    return Result::Close;
}

Result NavigateRowList(Model& model, MenuState& st, NavMask fired)
{
    std::vector<Row>& rows = ActiveRowVec(model, st);
    if (rows.empty())
    {
        return HasNav(fired, NavKey::Back) ? HandleBackAction(st) : Result::None;
    }
    int& focus = ActiveFocusRef(st);
    const int v_dir = NavDelta(fired, NavKey::Up, NavKey::Down);
    if (v_dir != 0)
    {
        focus = StepFocusable(rows, focus, v_dir);
    }
    Row& row = rows[static_cast<std::size_t>(focus)];
    Result res = Result::None;
    const int h_dir = NavDelta(fired, NavKey::Left, NavKey::Right);
    if (h_dir != 0 && row.kind == Row::Kind::Value)
    {
        res = AdjustRow(row, h_dir);
    }
    else if (h_dir < 0 && st.sub_view == SubViewKind::None)
    {
        st.in_tabs = true;
    }
    if (HasNav(fired, NavKey::Confirm))
    {
        res = ActivateRow(row, st);
    }
    return HasNav(fired, NavKey::Back) ? HandleBackAction(st) : res;
}

Result Navigate(Model& model, MenuState& st, NavMask fired)
{
    if (st.dialog)
    {
        return NavigateDialog(st, fired);
    }
    if (st.sub_view == SubViewKind::SaveStates)
    {
        return NavigateSaveGrid(model, st, fired);
    }
    if (st.sub_view == SubViewKind::None)
    {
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
    }
    return NavigateRowList(model, st, fired);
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
    const int steps = std::max(1, (row.max - row.min) / std::max(1, row.step));
    const int v =
        row.min + (static_cast<int>(std::lround(t * static_cast<float>(steps))) * row.step);
    if (v == row.get())
    {
        return Result::None;
    }
    row.set(v);
    return Result::Changed;
}

Result ClickRow(Row& row, const RowBox& b, MenuState& st, Vec2 pos)
{
    if (row.kind == Row::Kind::Value)
    {
        if (b.arrow_l.Contains(pos))
        {
            return AdjustRow(row, -1);
        }
        if (b.arrow_r.Contains(pos))
        {
            return AdjustRow(row, 1);
        }
        if (row.slider && !b.track.Empty())
        {
            return ClickSlider(row, b.track, pos.x);
        }
    }
    return ActivateRow(row, st);
}

Result HandleSaveGridMouse(const Layout& lay, const Model& model, MenuState& st, const Mouse& m,
                           bool moved)
{
    for (std::size_t i = 0U; i < kSaveActionCount; ++i)
    {
        if (m.clicked && lay.save_action_btns[i].Contains(m.pos))
        {
            st.save_action = static_cast<int>(i);
            return Result::None;
        }
    }
    for (std::size_t i = 0U; i < kSaveGridSlots; ++i)
    {
        if (!lay.save_cards[i].Contains(m.pos) || (!moved && !m.clicked))
        {
            continue;
        }
        st.sub_focus = static_cast<int>(i);
        return m.clicked ? RunSaveGridAction(model, st) : Result::None;
    }
    return Result::None;
}

Result HandleRowsMouse(const Layout& lay, Model& model, MenuState& st, const Mouse& m, bool moved)
{
    std::vector<Row>& rows = ActiveRowVec(model, st);
    for (const RowBox& b : lay.rows)
    {
        if (!b.row.Contains(m.pos) || (!moved && !m.clicked))
        {
            continue;
        }
        if (std::cmp_greater_equal(b.index, rows.size()) ||
            !rows[static_cast<std::size_t>(b.index)].Focusable())
        {
            continue;
        }
        st.in_tabs = false;
        ActiveFocusRef(st) = b.index;
        return m.clicked ? ClickRow(rows[static_cast<std::size_t>(b.index)], b, st, m.pos)
                         : Result::None;
    }
    return Result::None;
}

bool TryClickTab(const Layout& lay, Model& model, MenuState& st, Vec2 pos)
{
    if (st.sub_view != SubViewKind::None)
    {
        return false;
    }
    const int count = std::min(model.tab_count, static_cast<int>(kMaxMenuTabs));
    for (int i = 0; i < count; ++i)
    {
        if (lay.tabs[static_cast<std::size_t>(i)].Contains(pos))
        {
            SwitchTab(st, model, i);
            st.in_tabs = false;
            return true;
        }
    }
    return false;
}

Result HandleMouse(const Layout& lay, Model& model, MenuState& st, const Mouse& m)
{
    const bool moved = m.pos.x != st.last_mouse.x || m.pos.y != st.last_mouse.y;
    st.last_mouse = m.pos;
    if (st.dialog)
    {
        return HandleDialogMouse(lay, model, st, m);
    }
    if (m.right_clicked || (m.clicked && m.pos.x >= 0.0F && !lay.panel.Contains(m.pos)))
    {
        return HandleBackAction(st);
    }
    if (st.sub_view == SubViewKind::SaveStates)
    {
        return HandleSaveGridMouse(lay, model, st, m, moved);
    }
    if (m.clicked && TryClickTab(lay, model, st, m.pos))
    {
        return Result::None;
    }
    if (lay.list.Contains(m.pos) && m.wheel != 0.0F)
    {
        float& scroll = ActiveScrollRef(st);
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
    lay.help_bar = {lay.panel.x0 + pad, lay.footer.y0 - (f * kHelpHeightFrac) - (pad * kHalf),
                    lay.panel.x1 - pad, lay.footer.y0 - (pad * kHalf)};
    float rail_w = 0.0F;
    const int count = std::min(model.tab_count, static_cast<int>(kMaxMenuTabs));
    for (int i = 0; i < count; ++i)
    {
        rail_w = std::max(rail_w, c.Measure(model[static_cast<std::size_t>(i)].name, f, true).x);
    }
    rail_w += f * kRailPadFrac;
    const float top = lay.panel.y0 + pad;
    const float bottom = lay.help_bar.y0 - (pad * kHalf);
    lay.rail = {lay.panel.x0 + pad, top, lay.panel.x0 + pad + rail_w, bottom};
    lay.list = {lay.rail.x1 + pad, top, lay.panel.x1 - pad, bottom};
    const float title_h = f * kTitleHeightFrac;
    for (int i = 0; i < count; ++i)
    {
        const float y = lay.rail.y0 + title_h + (static_cast<float>(i) * f * kTabStepFrac);
        lay.tabs[static_cast<std::size_t>(i)] = {lay.rail.x0, y, lay.rail.x1,
                                                 y + (f * kTabHeightFrac)};
    }
}

RowBox BuildRowBox(const Canvas& c, const Layout& lay, const Row& r, int index, const Rect& full)
{
    const float f = lay.font;
    const float inner = f * kRowInnerPadFrac;
    const float left_x = full.x0 + (f * kCursorInsetFrac);
    RowBox b;
    b.index = index;
    b.row = ClipRect(full, lay.list);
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
    const float badge_w =
        r.badge.empty() ? 0.0F : MeasurePillBadge(c, r.badge, f * kBadgeFontScale) + (f * kHalf);
    const float lim = (b.track.Empty() ? value.x0 : b.track.x0) - f - badge_w;
    b.value = value;
    b.label = {left_x, full.y0, std::max(left_x, std::min(lim, left_x + c.Measure(r.label, f).x)),
               full.y1};
    return b;
}

void LayoutSaveGrid(const Layout& lay, Layout& out)
{
    const float f = lay.font;
    const float gap = f * kSaveGridGapFrac;
    const float bar_h = f * kSaveBarHeightFrac;
    const float btn_w = (lay.list.W() - (gap * static_cast<float>(kSaveActionCount - 1U))) /
                        static_cast<float>(kSaveActionCount);
    for (std::size_t i = 0U; i < kSaveActionCount; ++i)
    {
        const float x = lay.list.x0 + (static_cast<float>(i) * (btn_w + gap));
        out.save_action_btns[i] = {x, lay.list.y0, x + btn_w, lay.list.y0 + bar_h};
    }
    const float grid_y0 = lay.list.y0 + bar_h + gap;
    const float grid_h = std::max(1.0F, lay.list.y1 - grid_y0);
    const float cell_w = (lay.list.W() - (gap * static_cast<float>(kSaveGridCols - 1U))) /
                         static_cast<float>(kSaveGridCols);
    const float cell_h = (grid_h - (gap * static_cast<float>(kSaveGridRows - 1U))) /
                         static_cast<float>(kSaveGridRows);
    for (std::size_t idx = 0U; idx < kSaveGridSlots; ++idx)
    {
        const std::size_t row = idx / kSaveGridCols;
        const std::size_t col = idx % kSaveGridCols;
        const float x = lay.list.x0 + (static_cast<float>(col) * (cell_w + gap));
        const float y = grid_y0 + (static_cast<float>(row) * (cell_h + gap));
        out.save_cards[idx] = {x, y, x + cell_w, y + cell_h};
    }
}

void LayoutRows(const Canvas& c, std::span<const Row> rows, float scroll, Layout& lay,
                bool has_sub_header)
{
    const float header_off = has_sub_header ? (lay.font * kHeaderH) : 0.0F;
    const Rect area{lay.list.x0, lay.list.y0 + header_off, lay.list.x1, lay.list.y1};
    float y = area.y0 - scroll;
    lay.content_h = header_off;
    for (std::size_t i = 0U; i < rows.size(); ++i)
    {
        const Row& r = rows[i];
        const float h = RowHeight(r, lay.font);
        lay.content_h += h;
        const Rect full{area.x0, y, area.x1, y + h};
        y += h;
        if (full.Overlaps(area))
        {
            lay.rows.push_back(BuildRowBox(c, lay, r, static_cast<int>(i), full));
        }
    }
}

void LayoutDialog(const Canvas& c, const MenuState& st, Layout& lay)
{
    const float f = lay.font;
    const float dw = std::min(lay.panel.W() * kDialogMaxWidthFrac, f * kDialogWidthFontMult);
    lay.dialog_lines = WrapText(c, st.dialog_text, f, dw - (f * kDialogPadXFrac));
    const float dh = (static_cast<float>(lay.dialog_lines.size()) * f * kDialogLineHeightFrac) +
                     (f * kDialogChromeHeightFrac);
    const Vec2 mid((lay.panel.x0 + lay.panel.x1) * kHalf, (lay.panel.y0 + lay.panel.y1) * kHalf);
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
    const theme::UiTheme& theme;
    float font;
    float radius;
    float alpha;

    [[nodiscard]] Color32 Col(Color4 v) const { return Color(v, alpha); }

    [[nodiscard]] float CenterTextY(float cy, std::string_view s) const
    {
        return cy - (canvas.Measure(s, font).y * kHalf);
    }
};

void DrawSingleTab(const DrawCtx& ctx, const Rect& r, const std::string& name, bool active,
                   bool tab_focused, float text_off)
{
    if (active)
    {
        ctx.canvas.Fill(r, ctx.Col(ctx.theme.card_active), ctx.radius);
        ctx.canvas.Border(r, ctx.Col(tab_focused ? ctx.theme.accent : ctx.theme.border),
                          tab_focused ? ctx.canvas.Px(kFocusBorderPx) : 1.0F, ctx.radius);
    }
    const Vec2 t = ctx.canvas.Measure(name, ctx.font, true);
    ctx.canvas.Text(Vec2(r.x0 + text_off, r.y0 + ((r.H() - t.y) * kHalf)), ctx.font,
                    ctx.Col(active ? ctx.theme.text_primary : ctx.theme.text_secondary), name,
                    true);
    ctx.canvas.Note(ProbeKind::Label, "tab",
                    Rect{r.x0 + text_off, r.y0, r.x0 + text_off + t.x, r.y1});
}

void DrawTabs(const DrawCtx& ctx, const Layout& lay, const Model& model, const MenuState& st,
              std::string_view title)
{
    const float f = ctx.font;
    ctx.canvas.Text(
        Vec2(lay.rail.x0 + (f * kTitleOffsetXFrac), lay.rail.y0 + (f * kTitleOffsetYFrac)), f,
        ctx.Col(ctx.theme.accent), ctx.canvas.Fit(title, f, lay.rail.W()), true);
    if (model.vanilla)
    {
        const float bf = f * kBadgeFontScale;
        const float bw = MeasurePillBadge(ctx.canvas, "Vanilla", bf);
        DrawPillBadge(ctx.canvas, {lay.rail.x1 - bw, lay.rail.y0 + (f * kTitleOffsetYFrac)},
                      "Vanilla", bf, ctx.theme.card_active, ctx.theme.accent, ctx.alpha);
    }
    const float text_off = f * kTabTextOffsetXFrac;
    const int count = std::min(model.tab_count, static_cast<int>(kMaxMenuTabs));
    const bool tab_focused = st.in_tabs && st.sub_view == SubViewKind::None;
    for (int i = 0; i < count; ++i)
    {
        DrawSingleTab(ctx, lay.tabs[static_cast<std::size_t>(i)],
                      model[static_cast<std::size_t>(i)].name, i == st.tab, tab_focused, text_off);
    }
}

void DrawHeaderRow(const DrawCtx& ctx, const RowBox& b, const Row& r, float cy)
{
    const float f = ctx.font;
    const float text_x = b.row.x0 + (f * kRowInnerPadFrac);
    const float header_font = f * kHeaderFontScale;
    ctx.canvas.Text(Vec2(text_x, ctx.CenterTextY(cy, r.label)), header_font,
                    ctx.Col(ctx.theme.accent), r.label, true);
    ctx.canvas.Note(
        ProbeKind::Label, "header",
        Rect{text_x, b.row.y0, text_x + ctx.canvas.Measure(r.label, header_font).x, b.row.y1});
    ctx.canvas.Line(Vec2(b.row.x0, b.row.y1 - 1.0F), Vec2(b.row.x1, b.row.y1 - 1.0F),
                    ctx.Col(ctx.theme.border));
}

void DrawValueRow(const DrawCtx& ctx, const RowBox& b, const Row& r, float cy)
{
    const int v = r.get ? r.get() : r.min;
    const std::string vt = r.ValueText(v);
    const float tw = ctx.canvas.Measure(vt, ctx.font).x;
    const float mid = (b.arrow_l.x1 + b.arrow_r.x0) * kHalf;
    ctx.canvas.Text(Vec2(mid - (tw * kHalf), ctx.CenterTextY(cy, vt)), ctx.font,
                    ctx.Col(ctx.theme.text_primary), vt, true);
    ctx.canvas.Note(ProbeKind::Value, r.label, b.value);
    DrawChevron(ctx.canvas, b.arrow_l, -1.0F, v <= r.min, ctx.font, ctx.theme, ctx.alpha);
    DrawChevron(ctx.canvas, b.arrow_r, 1.0F, v >= r.max, ctx.font, ctx.theme, ctx.alpha);
    if (r.slider && !b.track.Empty())
    {
        const float frac =
            static_cast<float>(v - r.min) / static_cast<float>(std::max(1, r.max - r.min));
        DrawSliderTrack(ctx.canvas, b.track, frac, ctx.theme, ctx.alpha);
    }
}

void DrawNonValueDetail(const DrawCtx& ctx, const RowBox& b, const Row& r, float cy)
{
    if (r.kind == Row::Kind::Expander)
    {
        const char* glyph = r.expanded ? "v" : ">";
        const Vec2 gt = ctx.canvas.Measure(glyph, ctx.font, true);
        ctx.canvas.Text(Vec2(b.value.x1 - gt.x, ctx.CenterTextY(cy, glyph)), ctx.font,
                        ctx.Col(ctx.theme.accent), glyph, true);
        return;
    }
    if (r.detail)
    {
        const std::string d = r.detail();
        ctx.canvas.Text(Vec2(b.value.x0, ctx.CenterTextY(cy, d)), ctx.font,
                        ctx.Col(ctx.theme.text_secondary), d);
        ctx.canvas.Note(ProbeKind::Value, r.label, b.value);
    }
    if (r.kind == Row::Kind::SubView)
    {
        const Rect arrow{b.value.x1 - (ctx.font * kArrowW), b.row.y0, b.value.x1, b.row.y1};
        DrawChevron(ctx.canvas, arrow, 1.0F, false, ctx.font, ctx.theme, ctx.alpha);
    }
}

void DrawSingleRow(const DrawCtx& ctx, const RowBox& b, const Row& r, bool focused)
{
    const float cy = (b.row.y0 + b.row.y1) * kHalf;
    if (r.kind == Row::Kind::Header)
    {
        DrawHeaderRow(ctx, b, r, cy);
        return;
    }
    DrawFocusFrame(ctx.canvas, b.row, ctx.theme, ctx.alpha, ctx.radius, focused);
    if (focused)
    {
        DrawCursorSprite(ctx.canvas, {b.label.x0, cy}, ctx.font, ctx.theme, ctx.alpha);
    }
    const std::string label = ctx.canvas.Fit(r.label, ctx.font, b.label.W());
    ctx.canvas.Text(Vec2(b.label.x0, ctx.CenterTextY(cy, label)), ctx.font,
                    ctx.Col(ctx.theme.text_primary), label);
    ctx.canvas.Note(ProbeKind::Label, r.label, b.label);
    if (!r.badge.empty())
    {
        constexpr float kBadgePadYFrac = 0.18F;
        const float bf = ctx.font * kBadgeFontScale;
        const float bx = b.label.x0 + ctx.canvas.Measure(label, ctx.font).x + (ctx.font * kHalf);
        const float by =
            cy - (ctx.canvas.Measure(r.badge, bf, true).y * kHalf) - (bf * kBadgePadYFrac);
        DrawPillBadge(ctx.canvas, {bx, by}, r.badge, bf, ctx.theme.card_active, ctx.theme.accent,
                      ctx.alpha);
    }
    if (r.kind == Row::Kind::Value)
    {
        DrawValueRow(ctx, b, r, cy);
    }
    else
    {
        DrawNonValueDetail(ctx, b, r, cy);
    }
}

void DrawRows(const DrawCtx& ctx, const Layout& lay, const Model& model, const MenuState& st)
{
    const std::span<const Row> rows = ActiveRowSpan(model, st);
    const bool is_sub = st.sub_view != SubViewKind::None && st.sub_view != SubViewKind::SaveStates;
    if (is_sub && !model.sub_title.empty())
    {
        ctx.canvas.Text({lay.list.x0 + (ctx.font * kRowInnerPadFrac), lay.list.y0},
                        ctx.font * kHeaderFontScale, ctx.Col(ctx.theme.accent), model.sub_title,
                        true);
    }
    ctx.canvas.PushClipRect(lay.list, true);
    const int focused_index = st.sub_view != SubViewKind::None
                                  ? st.sub_focus
                                  : st.focus[static_cast<std::size_t>(st.tab)];
    for (const RowBox& b : lay.rows)
    {
        const bool focused = (!st.in_tabs || is_sub) && b.index == focused_index;
        DrawSingleRow(ctx, b, rows[static_cast<std::size_t>(b.index)], focused);
    }
    ctx.canvas.PopClipRect();
}

std::string SaveSlotSubLabel(const SaveGridSlot& s)
{
    if (s.corrupted)
    {
        return "Unreadable";
    }
    return s.occupied ? s.timestamp : "Empty";
}

void DrawSaveCard(const DrawCtx& ctx, const Rect& card, const SaveGridSlot& s, bool focused)
{
    const float f = ctx.font;
    ctx.canvas.Fill(card, ctx.Col(focused ? ctx.theme.card_active : ctx.theme.card), ctx.radius);
    DrawFocusFrame(ctx.canvas, card, ctx.theme, ctx.alpha, ctx.radius, focused);
    const float pad = f * kHalf;
    const Rect thumb{card.x0 + pad, card.y0 + pad, card.x1 - pad,
                     card.y0 + (card.H() * kSaveThumbRatio)};
    if (s.thumbnail != nullptr && s.occupied)
    {
        ctx.canvas.Image(s.thumbnail, thumb);
    }
    else
    {
        ctx.canvas.Fill(thumb, ctx.Col(ctx.theme.rail), ctx.radius * kHalf);
    }
    const std::string title = "Slot " + std::to_string(s.slot);
    const std::string sub = SaveSlotSubLabel(s);
    ctx.canvas.Text({card.x0 + pad, thumb.y1 + (pad * kHalf)}, f * kHelpFontScale,
                    ctx.Col(ctx.theme.text_primary), title, true);
    ctx.canvas.Text({card.x0 + pad, thumb.y1 + (pad * kHalf) + (f * kHelpFontScale)},
                    f * kBadgeFontScale,
                    ctx.Col(s.occupied ? ctx.theme.text_secondary : ctx.theme.text_muted),
                    ctx.canvas.Fit(sub, f * kBadgeFontScale, card.W() - (kDouble * pad)));
    ctx.canvas.Note(ProbeKind::Label, title, card);
}

void DrawSaveGrid(const DrawCtx& ctx, const Layout& lay, const Model& model, const MenuState& st)
{
    const float f = ctx.font;
    for (std::size_t i = 0U; i < kSaveActionCount; ++i)
    {
        const Rect& br = lay.save_action_btns[i];
        const bool sel = std::cmp_equal(i, st.save_action);
        ctx.canvas.Fill(br, ctx.Col(sel ? ctx.theme.card_active : ctx.theme.card), ctx.radius);
        ctx.canvas.Border(br, ctx.Col(sel ? ctx.theme.accent : ctx.theme.border),
                          sel ? ctx.canvas.Px(kFocusBorderPx) : 1.0F, ctx.radius);
        const Vec2 ts = ctx.canvas.Measure(kSaveActionNames[i], f, true);
        ctx.canvas.Text({br.x0 + ((br.W() - ts.x) * kHalf), br.y0 + ((br.H() - ts.y) * kHalf)}, f,
                        ctx.Col(sel ? ctx.theme.accent : ctx.theme.text_secondary),
                        kSaveActionNames[i], true);
    }
    for (std::size_t i = 0U; i < kSaveGridSlots; ++i)
    {
        DrawSaveCard(ctx, lay.save_cards[i], model.save_grid[i], std::cmp_equal(i, st.sub_focus));
    }
}

std::string FocusedHelpText(const Model& model, const MenuState& st)
{
    if (st.sub_view == SubViewKind::SaveStates)
    {
        return kSaveActionHelps[static_cast<std::size_t>(st.save_action)];
    }
    if (st.in_tabs && st.sub_view == SubViewKind::None)
    {
        return model[static_cast<std::size_t>(st.tab)].help;
    }
    const std::span<const Row> rows = ActiveRowSpan(model, st);
    const int focus = st.sub_view != SubViewKind::None ? st.sub_focus
                                                       : st.focus[static_cast<std::size_t>(st.tab)];
    if (focus >= 0 && std::cmp_less(focus, rows.size()))
    {
        return rows[static_cast<std::size_t>(focus)].help;
    }
    return {};
}

void DrawHelpBar(const DrawCtx& ctx, const Layout& lay, const Model& model, const MenuState& st)
{
    const float hf = ctx.font * kHelpFontScale;
    ctx.canvas.Line({lay.help_bar.x0, lay.help_bar.y0}, {lay.help_bar.x1, lay.help_bar.y0},
                    ctx.Col(ctx.theme.border));
    const std::string raw = FocusedHelpText(model, st);
    const std::string fit = ctx.canvas.Fit(raw, hf, lay.help_bar.W());
    const float ty = lay.help_bar.y0 + ((lay.help_bar.H() - ctx.canvas.Measure(fit, hf).y) * kHalf);
    ctx.canvas.Text({lay.help_bar.x0, ty}, hf, ctx.Col(ctx.theme.text_secondary), fit);
    ctx.canvas.Note(ProbeKind::Region, "help-bar", lay.help_bar);
}

void DrawDialog(const DrawCtx& ctx, const Layout& lay, const MenuState& st)
{
    const float f = ctx.font;
    ctx.canvas.Fill(lay.panel, ctx.Col(Color4(0.0F, 0.0F, 0.0F, kDialogScrimAlpha)), ctx.radius);
    DrawThemedPanel(ctx.canvas, lay.dialog, ctx.theme, ctx.alpha, ctx.radius);
    ctx.canvas.Note(ProbeKind::Region, "dialog", lay.dialog);
    float y = lay.dialog.y0 + f;
    for (const std::string& line : lay.dialog_lines)
    {
        ctx.canvas.Text(Vec2(lay.dialog.x0 + f, y), f, ctx.Col(ctx.theme.text_primary), line);
        y += f * kDialogLineHeightFrac;
    }
    static constexpr std::array<const char*, 2> kButtons = {"Cancel", "Confirm"};
    for (int i = 0; i < 2; ++i)
    {
        const Rect& r = lay.dialog_btn[static_cast<std::size_t>(i)];
        const bool sel = st.dialog_btn == i;
        ctx.canvas.Fill(r, ctx.Col(sel ? ctx.theme.card_active : ctx.theme.card), ctx.radius);
        ctx.canvas.Border(r, ctx.Col(sel ? ctx.theme.accent : ctx.theme.border),
                          sel ? ctx.canvas.Px(kFocusBorderPx) : 1.0F, ctx.radius);
        const Vec2 t = ctx.canvas.Measure(kButtons[static_cast<std::size_t>(i)], f, true);
        ctx.canvas.Text(Vec2(r.x0 + ((r.W() - t.x) * kHalf), r.y0 + ((r.H() - t.y) * kHalf)), f,
                        ctx.Col(i == 1 ? ctx.theme.danger : ctx.theme.text_primary),
                        kButtons[static_cast<std::size_t>(i)], true);
    }
}

Rect ResolveFocusedRect(const Layout& lay, const MenuState& st)
{
    if (st.dialog)
    {
        return lay.dialog_btn[static_cast<std::size_t>(std::clamp(st.dialog_btn, 0, 1))];
    }
    if (st.sub_view == SubViewKind::SaveStates)
    {
        return lay.save_cards[static_cast<std::size_t>(
            std::clamp(st.sub_focus, 0, static_cast<int>(kSaveGridSlots) - 1))];
    }
    if (st.in_tabs && st.sub_view == SubViewKind::None)
    {
        return lay.tabs[static_cast<std::size_t>(
            std::clamp(st.tab, 0, static_cast<int>(kMaxMenuTabs) - 1))];
    }
    const int target = st.sub_view != SubViewKind::None
                           ? st.sub_focus
                           : st.focus[static_cast<std::size_t>(st.tab)];
    for (const RowBox& b : lay.rows)
    {
        if (b.index == target)
        {
            return b.row;
        }
    }
    return {};
}

} // namespace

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
    if (st.sub_view == SubViewKind::SaveStates)
    {
        LayoutSaveGrid(lay, lay);
    }
    else
    {
        const bool has_sub_hdr = st.sub_view != SubViewKind::None && !model.sub_title.empty();
        const float scroll = st.sub_view != SubViewKind::None
                                 ? st.sub_scroll
                                 : st.scroll[static_cast<std::size_t>(
                                       std::clamp(st.tab, 0, std::max(1, model.tab_count) - 1))];
        LayoutRows(c, ActiveRowSpan(model, st), scroll, lay, has_sub_hdr);
    }
    if (st.dialog)
    {
        LayoutDialog(c, st, lay);
    }
    lay.focused_rect = ResolveFocusedRect(lay, st);
    return lay;
}

Result Update(const Canvas& c, Model& model, MenuState& st, NavMask fired, const Mouse& mouse)
{
    ClampFocus(st, model);
    const Layout lay = ComputeLayout(c, model, st);
    Result res = HandleMouse(lay, model, st, mouse);
    const Result nav = Navigate(model, st, fired);
    if (nav != Result::None)
    {
        res = nav;
    }
    ClampFocus(st, model);
    if (fired != 0U)
    {
        KeepFocusVisible(ComputeLayout(c, model, st), model, st);
    }
    if (st.sub_view != SubViewKind::SaveStates)
    {
        float& scroll = ActiveScrollRef(st);
        scroll = std::clamp(scroll, 0.0F, std::max(0.0F, lay.content_h - lay.list.H()));
    }
    return res;
}

void Draw(const Canvas& c, const Model& model, const MenuState& st, Device device,
          const Keybindings& bindings, float alpha, std::string_view title,
          const theme::UiTheme& ui_theme)
{
    const Layout lay = ComputeLayout(c, model, st);
    const DrawCtx ctx{c, ui_theme, lay.font, lay.font * kRadiusFrac, alpha};
    c.Fill(c.Frame().Window(), ctx.Col(Color4(0.0F, 0.0F, 0.0F, kScrimAlpha)));
    DrawThemedPanel(c, lay.panel, ui_theme, alpha, ctx.radius);
    c.Note(ProbeKind::Region, "menu", lay.panel);
    if (!lay.focused_rect.Empty())
    {
        c.Note(ProbeKind::Region, "focus", lay.focused_rect);
    }
    DrawTabs(ctx, lay, model, st, title);
    if (st.sub_view == SubViewKind::SaveStates)
    {
        DrawSaveGrid(ctx, lay, model, st);
    }
    else
    {
        DrawRows(ctx, lay, model, st);
    }
    DrawHelpBar(ctx, lay, model, st);
    std::span<const HintSpec> hints(kMenuHints);
    if (st.sub_view == SubViewKind::SaveStates)
    {
        hints = kSaveGridHints;
    }
    else if (st.sub_view != SubViewKind::None)
    {
        hints = kSubViewHints;
    }
    DrawHints(c, lay.footer, lay.font * kFooterFontScale, hints, bindings, device, true, &ui_theme);
    c.Note(ProbeKind::Region, "menu-footer", lay.footer);
    if (st.dialog)
    {
        DrawDialog(ctx, lay, st);
    }
}

Row Toggle(std::string label, bool& value, std::string help)
{
    return Choice(
        std::move(label), {"Off", "On"}, [&value] { return value ? 1 : 0; },
        [&value](int v) { value = v != 0; }, std::move(help));
}

Row Choice(std::string label, std::vector<std::string> options, std::function<int()> get,
           std::function<void(int)> set, std::string help, std::string badge)
{
    Row r;
    r.kind = Row::Kind::Value;
    r.label = std::move(label);
    r.help = std::move(help);
    r.badge = std::move(badge);
    r.max = static_cast<int>(options.size()) - 1;
    r.options = std::move(options);
    r.get = std::move(get);
    r.set = std::move(set);
    return r;
}

Row Slider(std::string label, int min, int max, int step, std::string unit,
           std::function<int()> get, std::function<void(int)> set, std::string help,
           std::string badge)
{
    Row r;
    r.kind = Row::Kind::Value;
    r.label = std::move(label);
    r.help = std::move(help);
    r.badge = std::move(badge);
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
           std::string confirm, std::string help, std::string badge)
{
    Row r;
    r.label = std::move(label);
    r.help = std::move(help);
    r.badge = std::move(badge);
    r.run = std::move(run);
    r.detail = std::move(detail);
    r.confirm = std::move(confirm);
    return r;
}

Row Expander(std::string label, bool expanded, std::function<void()> toggle, std::string help)
{
    Row r;
    r.kind = Row::Kind::Expander;
    r.label = std::move(label);
    r.help = std::move(help);
    r.expanded = expanded;
    r.run = std::move(toggle);
    return r;
}

Row SubViewRow(std::string label, std::function<void()> open, std::function<std::string()> detail,
               std::string help)
{
    Row r;
    r.kind = Row::Kind::SubView;
    r.label = std::move(label);
    r.help = std::move(help);
    r.detail = std::move(detail);
    r.run = std::move(open);
    return r;
}

Row Header(std::string label)
{
    Row r;
    r.kind = Row::Kind::Header;
    r.label = std::move(label);
    return r;
}

} // namespace engine::ui
