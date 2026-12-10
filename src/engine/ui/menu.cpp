#include "engine/ui/menu.h"

#include "engine/keybindings.h"
#include "engine/ui/backend.h"
#include "engine/ui/canvas.h"
#include "engine/ui/prompts.h"
#include "engine/ui/theme.h"
#include "engine/ui/widgets.h"
#include "machine/ui_skin.h"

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
constexpr float kGameGlyphBaseH = 12.0F;
constexpr float kRowH = 2.4F;
constexpr float kGameRowH = 1.65F;
constexpr float kHeaderH = 1.85F;
constexpr float kGameHeaderH = 1.35F;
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
constexpr float kGameRailExtraFrac = 3.2F;
constexpr float kTitleHeightFrac = 2.2F;
constexpr float kTabStepFrac = 2.5F;
constexpr float kTabHeightFrac = 2.3F;
constexpr float kGameTabStepFrac = 1.9F;
constexpr float kGameTabHeightFrac = 1.7F;
constexpr float kRowInnerPadFrac = 0.8F;
constexpr float kCursorInsetFrac = 2.45F;
constexpr float kGameCursorInsetFrac = 2.85F;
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
constexpr float kGameScrimAlpha = 0.42F;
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
constexpr float kGameSaveThumbRatio = 0.52F;
constexpr std::size_t kSaveActionCount = 3U;

constexpr std::array<const char*, kSaveActionCount> kSaveActionNames = {"Load", "Save", "Delete"};
constexpr std::array<const char*, kSaveActionCount> kSaveActionHelps = {
    "Load the selected save state slot.",
    "Overwrite the selected save state slot with the current game.",
    "Delete the selected save state slot (asks for confirmation).",
};
constexpr std::array<std::size_t, kMaxMenuTabs> kTabIconIds = {6U, 10U, 15U, 8U, 14U};

Rect ClipRect(const Rect& r, const Rect& to)
{
    return {std::max(r.x0, to.x0), std::max(r.y0, to.y0), std::min(r.x1, to.x1),
            std::min(r.y1, to.y1)};
}

float RowHeight(const Row& r, float f, bool game_style)
{
    if (game_style)
    {
        return r.kind == Row::Kind::Header ? kGameHeaderH * f : kGameRowH * f;
    }
    return r.kind == Row::Kind::Header ? kHeaderH * f : kRowH * f;
}

std::size_t RowIconId(const Row& r) noexcept
{
    constexpr std::size_t kIconSlider = 15U;
    constexpr std::size_t kIconValue = 9U;
    constexpr std::size_t kIconSubView = 10U;
    constexpr std::size_t kIconExpanded = 11U;
    constexpr std::size_t kIconCollapsed = 12U;
    constexpr std::size_t kIconAction = 6U;
    switch (r.kind)
    {
    case Row::Kind::Value:
        return r.slider ? kIconSlider : kIconValue;
    case Row::Kind::SubView:
        return kIconSubView;
    case Row::Kind::Expander:
        return r.expanded ? kIconExpanded : kIconCollapsed;
    case Row::Kind::Action:
        return kIconAction;
    case Row::Kind::Header:
        return 0U;
    }
    return kIconAction;
}

int FirstFocusable(std::span<const Row> rows)
{
    const auto it = std::ranges::find_if(rows, [](const Row& r) { return r.Focusable(); });
    return it == rows.end() ? 0 : static_cast<int>(it - rows.begin());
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

template <typename ModelT> auto& ActiveRows(ModelT& model, const MenuState& st)
{
    if (st.sub_view != SubViewKind::None && st.sub_view != SubViewKind::SaveStates)
    {
        return model.sub_rows;
    }
    const int tab = std::clamp(st.tab, 0, std::max(1, model.tab_count) - 1);
    return model[static_cast<std::size_t>(tab)].rows;
}

std::span<const Row> ActiveRowSpan(const Model& model, const MenuState& st)
{
    return ActiveRows(model, st);
}

std::vector<Row>& ActiveRowVec(Model& model, const MenuState& st)
{
    return ActiveRows(model, st);
}

int& ActiveFocusRef(MenuState& st)
{
    return st.sub_view != SubViewKind::None ? st.sub_focus
                                            : st.focus[static_cast<std::size_t>(st.tab)];
}

float& ActiveScrollRef(MenuState& st)
{
    return st.sub_view != SubViewKind::None ? st.sub_scroll
                                            : st.scroll[static_cast<std::size_t>(st.tab)];
}

float ValueTextWidth(const Canvas& c, const Row& r, float f, const theme::UiTheme& ui_theme)
{
    if (r.kind == Row::Kind::Action || r.kind == Row::Kind::SubView)
    {
        const float dw = r.detail ? MeasureUiText(c, r.detail(), f, ui_theme).x : 0.0F;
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
            w = std::max(w, MeasureUiText(c, r.ValueText(v), f, ui_theme, true).x);
        }
        return w;
    }
    for (const std::string& o : r.options)
    {
        w = std::max(w, MeasureUiText(c, o, f, ui_theme, true).x);
    }
    return w;
}

std::vector<std::string> WrapText(const Canvas& c, const std::string& text, float f, float max_w,
                                  const theme::UiTheme& ui_theme)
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
        if (!line.empty() && MeasureUiText(c, next, f, ui_theme).x > max_w)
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

void EmitSfx(machine::SkinSfxId* sfx_out, machine::SkinSfxId id) noexcept
{
    if (sfx_out != nullptr)
    {
        *sfx_out = id;
    }
}

Result ActivateRow(Row& r, MenuState& st, machine::SkinSfxId* sfx_out)
{
    if (r.kind == Row::Kind::Value)
    {
        if (r.slider || !r.get || !r.set)
        {
            return Result::None;
        }
        const int cur = r.get();
        r.set(cur >= r.max ? r.min : std::clamp(cur + r.step, r.min, r.max));
        EmitSfx(sfx_out, machine::SkinSfxId::Toggle);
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
        EmitSfx(sfx_out, machine::SkinSfxId::Open);
        return Result::None;
    }
    r.run();
    EmitSfx(sfx_out,
            r.kind == Row::Kind::SubView ? machine::SkinSfxId::Open : machine::SkinSfxId::Confirm);
    return Result::Changed;
}

Result AdjustRow(Row& r, int dir, machine::SkinSfxId* sfx_out)
{
    if (r.kind != Row::Kind::Value || !r.get || !r.set)
    {
        return Result::None;
    }
    const int cur = r.get();
    const int next = std::clamp(cur + (dir * r.step), r.min, r.max);
    if (next == cur)
    {
        EmitSfx(sfx_out, machine::SkinSfxId::Error);
        return Result::None;
    }
    r.set(next);
    EmitSfx(sfx_out, machine::SkinSfxId::Toggle);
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

void KeepFocusVisible(const Layout& lay, const Model& model, MenuState& st, bool game_style)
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
        y += RowHeight(rows[static_cast<std::size_t>(i)], lay.font, game_style);
    }
    const float h = RowHeight(rows[static_cast<std::size_t>(focus)], lay.font, game_style);
    if (y < scroll)
    {
        scroll = focus == FirstFocusable(rows) ? 0.0F : y;
    }
    else if (y + h > scroll + lay.list.H())
    {
        scroll = y + h - lay.list.H();
    }
}

Result NavigateDialog(MenuState& st, NavMask fired, machine::SkinSfxId* sfx_out)
{
    if (HasNav(fired, NavKey::Left) || HasNav(fired, NavKey::Right))
    {
        const int next = HasNav(fired, NavKey::Right) ? 1 : 0;
        if (next != st.dialog_btn)
        {
            st.dialog_btn = next;
            EmitSfx(sfx_out, machine::SkinSfxId::Move);
        }
    }
    if (HasNav(fired, NavKey::Back))
    {
        st.dialog = false;
        EmitSfx(sfx_out, machine::SkinSfxId::Cancel);
        return Result::None;
    }
    if (HasNav(fired, NavKey::Confirm))
    {
        st.dialog = false;
        if (st.dialog_btn == 1 && st.dialog_run)
        {
            st.dialog_run();
            EmitSfx(sfx_out, machine::SkinSfxId::Decide);
            return Result::Changed;
        }
        EmitSfx(sfx_out, machine::SkinSfxId::Cancel);
    }
    return Result::None;
}

Result RunSaveGridAction(const Model& model, MenuState& st, machine::SkinSfxId* sfx_out)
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
        EmitSfx(sfx_out, machine::SkinSfxId::Open);
        return Result::None;
    }
    model.save_grid_run(slot, act);
    EmitSfx(sfx_out, machine::SkinSfxId::Decide);
    return Result::Changed;
}

Result NavigateSaveGrid(const Model& model, MenuState& st, NavMask fired,
                        machine::SkinSfxId* sfx_out)
{
    const int prev_focus = st.sub_focus;
    const int col = st.sub_focus % static_cast<int>(kSaveGridCols);
    const int row = st.sub_focus / static_cast<int>(kSaveGridCols);
    const int next_col = std::clamp(col + NavDelta(fired, NavKey::Left, NavKey::Right), 0,
                                    static_cast<int>(kSaveGridCols) - 1);
    const int next_row = std::clamp(row + NavDelta(fired, NavKey::Up, NavKey::Down), 0,
                                    static_cast<int>(kSaveGridRows) - 1);
    st.sub_focus = (next_row * static_cast<int>(kSaveGridCols)) + next_col;
    if (st.sub_focus != prev_focus)
    {
        EmitSfx(sfx_out, machine::SkinSfxId::Move);
    }
    const int act_dir = NavDelta(fired, NavKey::TabPrev, NavKey::TabNext);
    if (act_dir != 0)
    {
        const int next_act =
            std::clamp(st.save_action + act_dir, 0, static_cast<int>(kSaveActionCount) - 1);
        if (next_act != st.save_action)
        {
            st.save_action = next_act;
            EmitSfx(sfx_out, machine::SkinSfxId::Toggle);
        }
    }
    if (HasNav(fired, NavKey::Back))
    {
        st.sub_view = SubViewKind::None;
        EmitSfx(sfx_out, machine::SkinSfxId::Cancel);
        return Result::None;
    }
    if (HasNav(fired, NavKey::Confirm))
    {
        return RunSaveGridAction(model, st, sfx_out);
    }
    return Result::None;
}

Result NavigateTabs(Model& model, MenuState& st, NavMask fired, machine::SkinSfxId* sfx_out)
{
    const int dir = NavDelta(fired, NavKey::Up, NavKey::Down);
    if (dir != 0)
    {
        const int prev = st.tab;
        SwitchTab(st, model, st.tab + dir);
        if (st.tab != prev)
        {
            EmitSfx(sfx_out, machine::SkinSfxId::Move);
        }
    }
    if (HasNav(fired, NavKey::Right) || HasNav(fired, NavKey::Confirm))
    {
        st.in_tabs = false;
        EmitSfx(sfx_out, machine::SkinSfxId::Confirm);
    }
    if (HasNav(fired, NavKey::Back))
    {
        EmitSfx(sfx_out, machine::SkinSfxId::Cancel);
        return Result::Close;
    }
    return Result::None;
}

Result HandleBackAction(MenuState& st, machine::SkinSfxId* sfx_out)
{
    EmitSfx(sfx_out, machine::SkinSfxId::Cancel);
    if (st.sub_view != SubViewKind::None)
    {
        st.sub_view = SubViewKind::None;
        return Result::None;
    }
    return Result::Close;
}

Result NavigateRowList(Model& model, MenuState& st, NavMask fired, machine::SkinSfxId* sfx_out)
{
    std::vector<Row>& rows = ActiveRowVec(model, st);
    if (rows.empty())
    {
        return HasNav(fired, NavKey::Back) ? HandleBackAction(st, sfx_out) : Result::None;
    }
    int& focus = ActiveFocusRef(st);
    const int v_dir = NavDelta(fired, NavKey::Up, NavKey::Down);
    if (v_dir != 0)
    {
        const int next_focus = StepFocusable(rows, focus, v_dir);
        if (next_focus != focus)
        {
            focus = next_focus;
            EmitSfx(sfx_out, machine::SkinSfxId::Move);
        }
    }
    Row& row = rows[static_cast<std::size_t>(focus)];
    Result res = Result::None;
    const int h_dir = NavDelta(fired, NavKey::Left, NavKey::Right);
    if (h_dir != 0 && row.kind == Row::Kind::Value)
    {
        res = AdjustRow(row, h_dir, sfx_out);
    }
    else if (h_dir < 0 && st.sub_view == SubViewKind::None)
    {
        st.in_tabs = true;
        EmitSfx(sfx_out, machine::SkinSfxId::Move);
    }
    if (HasNav(fired, NavKey::Confirm))
    {
        res = ActivateRow(row, st, sfx_out);
    }
    return HasNav(fired, NavKey::Back) ? HandleBackAction(st, sfx_out) : res;
}

Result Navigate(Model& model, MenuState& st, NavMask fired, machine::SkinSfxId* sfx_out)
{
    if (st.dialog)
    {
        return NavigateDialog(st, fired, sfx_out);
    }
    if (st.sub_view == SubViewKind::SaveStates)
    {
        return NavigateSaveGrid(model, st, fired, sfx_out);
    }
    if (st.sub_view == SubViewKind::None)
    {
        const int tab_dir = NavDelta(fired, NavKey::TabPrev, NavKey::TabNext);
        if (tab_dir != 0)
        {
            const int prev = st.tab;
            SwitchTab(st, model, st.tab + tab_dir);
            if (st.tab != prev)
            {
                EmitSfx(sfx_out, machine::SkinSfxId::Toggle);
            }
            return Result::None;
        }
        if (st.in_tabs)
        {
            return NavigateTabs(model, st, fired, sfx_out);
        }
    }
    return NavigateRowList(model, st, fired, sfx_out);
}

Result HandleDialogMouse(const Layout& lay, Model& model, MenuState& st, const Mouse& m,
                         machine::SkinSfxId* sfx_out)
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
            return Navigate(model, st, Bit(NavKey::Confirm), sfx_out);
        }
    }
    return Result::None;
}

Result ClickSlider(Row& row, const Rect& track, float x, machine::SkinSfxId* sfx_out)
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
    EmitSfx(sfx_out, machine::SkinSfxId::Toggle);
    return Result::Changed;
}

Result ClickRow(Row& row, const RowBox& b, MenuState& st, Vec2 pos, machine::SkinSfxId* sfx_out)
{
    if (row.kind == Row::Kind::Value)
    {
        if (b.arrow_l.Contains(pos))
        {
            return AdjustRow(row, -1, sfx_out);
        }
        if (b.arrow_r.Contains(pos))
        {
            return AdjustRow(row, 1, sfx_out);
        }
        if (row.slider && !b.track.Empty())
        {
            return ClickSlider(row, b.track, pos.x, sfx_out);
        }
    }
    return ActivateRow(row, st, sfx_out);
}

Result HandleSaveGridMouse(const Layout& lay, const Model& model, MenuState& st, const Mouse& m,
                           bool moved, machine::SkinSfxId* sfx_out)
{
    for (std::size_t i = 0U; i < kSaveActionCount; ++i)
    {
        if (m.clicked && lay.save_action_btns[i].Contains(m.pos))
        {
            st.save_action = static_cast<int>(i);
            EmitSfx(sfx_out, machine::SkinSfxId::Toggle);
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
        return m.clicked ? RunSaveGridAction(model, st, sfx_out) : Result::None;
    }
    return Result::None;
}

Result HandleRowsMouse(const Layout& lay, Model& model, MenuState& st, const Mouse& m, bool moved,
                       machine::SkinSfxId* sfx_out)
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
        return m.clicked ? ClickRow(rows[static_cast<std::size_t>(b.index)], b, st, m.pos, sfx_out)
                         : Result::None;
    }
    return Result::None;
}

int TabAt(const Layout& lay, const Model& model, const MenuState& st, Vec2 pos)
{
    if (st.sub_view != SubViewKind::None)
    {
        return -1;
    }
    const int count = std::min(model.tab_count, static_cast<int>(kMaxMenuTabs));
    for (int i = 0; i < count; ++i)
    {
        if (lay.tabs[static_cast<std::size_t>(i)].Contains(pos))
        {
            return i;
        }
    }
    return -1;
}

bool TryClickTab(const Layout& lay, Model& model, MenuState& st, Vec2 pos,
                 machine::SkinSfxId* sfx_out)
{
    const int i = TabAt(lay, model, st, pos);
    if (i < 0)
    {
        return false;
    }
    SwitchTab(st, model, i);
    st.in_tabs = false;
    EmitSfx(sfx_out, machine::SkinSfxId::Toggle);
    return true;
}

// Hovering the rail behaves like moving through it with the keyboard: it focuses and shows the tab.
bool TryHoverTab(const Layout& lay, Model& model, MenuState& st, Vec2 pos)
{
    const int i = TabAt(lay, model, st, pos);
    if (i < 0)
    {
        return false;
    }
    if (i != st.tab)
    {
        SwitchTab(st, model, i);
    }
    st.in_tabs = true;
    return true;
}

Result HandleMouse(const Layout& lay, Model& model, MenuState& st, const Mouse& m,
                   machine::SkinSfxId* sfx_out)
{
    const bool moved = m.pos.x != st.last_mouse.x || m.pos.y != st.last_mouse.y;
    st.last_mouse = m.pos;
    if (st.dialog)
    {
        return HandleDialogMouse(lay, model, st, m, sfx_out);
    }
    if (m.right_clicked || (m.clicked && m.pos.x >= 0.0F && !lay.panel.Contains(m.pos)))
    {
        return HandleBackAction(st, sfx_out);
    }
    if (st.sub_view == SubViewKind::SaveStates)
    {
        return HandleSaveGridMouse(lay, model, st, m, moved, sfx_out);
    }
    if (m.clicked && TryClickTab(lay, model, st, m.pos, sfx_out))
    {
        return Result::None;
    }
    if (moved && TryHoverTab(lay, model, st, m.pos))
    {
        return Result::None;
    }
    if (lay.list.Contains(m.pos) && m.wheel != 0.0F)
    {
        float& scroll = ActiveScrollRef(st);
        scroll = std::clamp(scroll - (m.wheel * lay.font * kWheelScrollRows), 0.0F,
                            std::max(0.0F, lay.content_h - lay.list.H()));
    }
    return HandleRowsMouse(lay, model, st, m, moved, sfx_out);
}

float ComputeGameRailWidth(const Canvas& c, const Model& model, float f, float frame_inset,
                           float panel_w, const theme::UiTheme& ui_theme)
{
    constexpr float kGameRailMaxFrac = 0.30F;
    float rail_w = MeasureUiText(c, "Controls", f, ui_theme, true).x;
    const int count = std::min(model.tab_count, static_cast<int>(kMaxMenuTabs));
    for (int i = 0; i < count; ++i)
    {
        rail_w = std::max(
            rail_w, MeasureUiText(c, model[static_cast<std::size_t>(i)].name, f, ui_theme, true).x);
    }
    rail_w += (f * kGameRailExtraFrac) + (frame_inset * kDouble);
    return std::min(rail_w, panel_w * kGameRailMaxFrac);
}

void LayoutGamePanels(const Canvas& c, const Model& model, Layout& lay,
                      const theme::UiTheme& ui_theme)
{
    constexpr float kGameScrollGapPx = 3.0F;
    constexpr float kBarPadPx = 8.0F;
    constexpr float kTitleHeightMult = 1.65F;
    const UiFrame& fr = c.Frame();
    const auto sf = static_cast<float>(GamePixelScale(c));
    const float f = kGameGlyphBaseH * sf;
    lay.font = f;
    const float m = std::floor(c.Px(kPanelMarginPx));
    const float gap = std::max(sf * 4.0F, 6.0F);
    const float frame_inset = sf * kBarPadPx;
    const float pw = std::min(fr.size.x - (kDouble * m), c.Px(kPanelMaxWidthPx));
    const float px0 = std::floor((fr.size.x - pw) * kHalf);
    lay.panel = {px0, m, px0 + pw, fr.size.y - m};
    const float bar_h = f + (sf * kBarPadPx);
    lay.help_bar = {lay.panel.x0, lay.panel.y0, lay.panel.x1, lay.panel.y0 + bar_h};
    lay.footer = {lay.panel.x0, lay.panel.y1 - bar_h, lay.panel.x1, lay.panel.y1};
    const float body_top = lay.help_bar.y1 + gap;
    const float body_bot = lay.footer.y0 - gap;
    const float rail_w = ComputeGameRailWidth(c, model, f, frame_inset, lay.panel.W(), ui_theme);
    lay.rail = {lay.panel.x0, body_top, lay.panel.x0 + rail_w, body_bot};
    lay.list_frame = {lay.rail.x1 + gap, body_top, lay.panel.x1, body_bot};
    const float inner_pad = frame_inset + (sf * 2.0F);
    lay.scrollbar = {lay.list_frame.x1 - inner_pad - (sf * kBarPadPx),
                     lay.list_frame.y0 + inner_pad, lay.list_frame.x1 - inner_pad,
                     lay.list_frame.y1 - inner_pad};
    lay.list = {lay.list_frame.x0 + inner_pad, lay.list_frame.y0 + inner_pad,
                lay.scrollbar.x0 - (sf * kGameScrollGapPx), lay.list_frame.y1 - inner_pad};
    const int count = std::min(model.tab_count, static_cast<int>(kMaxMenuTabs));
    const float title_h = f * kTitleHeightMult;
    for (int i = 0; i < count; ++i)
    {
        const float y =
            lay.rail.y0 + inner_pad + title_h + (static_cast<float>(i) * f * kGameTabStepFrac);
        lay.tabs[static_cast<std::size_t>(i)] = {
            lay.rail.x0 + inner_pad, y, lay.rail.x1 - inner_pad, y + (f * kGameTabHeightFrac)};
    }
}

void LayoutPanels(const Canvas& c, const Model& model, Layout& lay, const theme::UiTheme& ui_theme)
{
    if (ui_theme.HasGameStyle())
    {
        LayoutGamePanels(c, model, lay, ui_theme);
        return;
    }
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
    lay.list_frame = lay.list;
    const float title_h = f * kTitleHeightFrac;
    for (int i = 0; i < count; ++i)
    {
        const float y = lay.rail.y0 + title_h + (static_cast<float>(i) * f * kTabStepFrac);
        lay.tabs[static_cast<std::size_t>(i)] = {lay.rail.x0, y, lay.rail.x1,
                                                 y + (f * kTabHeightFrac)};
    }
}

constexpr float kSliderGapFrac = 0.6F;
constexpr float kGameSliderFrac = 0.24F;

Rect SliderTrackRect(const Layout& lay, const Rect& value, const Rect& full)
{
    const float tw = lay.slider_track_w;
    if (tw <= 0.0F)
    {
        return {};
    }
    const float x1 = value.x0 - (lay.font * kSliderGapFrac);
    const float h = full.H();
    return {x1 - tw, full.y0 + (h * kTrackTopFrac), x1, full.y0 + (h * kTrackBottomFrac)};
}

RowBox BuildRowBox(const Canvas& c, const Layout& lay, const Row& r, int index, const Rect& full,
                   const theme::UiTheme& ui_theme)
{
    const float f = lay.font;
    const bool gs = ui_theme.HasGameStyle();
    const float inner = f * kRowInnerPadFrac;
    const float left_x = full.x0 + (f * (gs ? kGameCursorInsetFrac : kCursorInsetFrac));
    RowBox b;
    b.index = index;
    b.row = ClipRect(full, lay.list);
    if (r.kind == Row::Kind::Header)
    {
        return b;
    }
    const float text_w = ValueTextWidth(c, r, f, ui_theme);
    const float vx1 = full.x1 - inner;
    const float col_w = text_w > 0.0F ? std::max(text_w, lay.value_col_w) : 0.0F;
    Rect value{};
    if (r.kind == Row::Kind::Value)
    {
        const float aw = f * kArrowW;
        const float vw = lay.value_col_w > 0.0F ? lay.value_col_w : text_w + (kDouble * aw);
        value = {vx1 - vw, full.y0, vx1, full.y1};
        b.arrow_l = {value.x0, full.y0, value.x0 + aw, full.y1};
        b.arrow_r = {value.x1 - aw, full.y0, value.x1, full.y1};
        if (r.slider)
        {
            b.track = SliderTrackRect(lay, value, full);
        }
    }
    else
    {
        value = {vx1 - col_w, full.y0, vx1, full.y1};
    }
    const float badge_w =
        r.badge.empty() ? 0.0F : MeasurePillBadge(c, r.badge, f * kBadgeFontScale) + (f * kHalf);
    const float lim = (b.track.Empty() ? value.x0 : b.track.x0) - f - badge_w;
    b.value = ClipRect(value, lay.list);
    b.label = ClipRect(
        {left_x, full.y0,
         std::max(left_x, std::min(lim, left_x + MeasureUiText(c, r.label, f, ui_theme).x)),
         full.y1},
        lay.list);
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

// Every row with a right-hand value shares one column, so dividers, arrows and values line up.
float SharedValueColumnWidth(const Canvas& c, std::span<const Row> rows, const Layout& lay,
                             const theme::UiTheme& ui_theme)
{
    constexpr float kMaxValueColFrac = 0.45F;
    float col = 0.0F;
    for (const Row& r : rows)
    {
        if (r.kind == Row::Kind::Header)
        {
            continue;
        }
        const float tw = ValueTextWidth(c, r, lay.font, ui_theme);
        col = std::max(col, r.kind == Row::Kind::Value ? tw + (kDouble * lay.font * kArrowW) : tw);
    }
    return std::min(col, lay.list.W() * kMaxValueColFrac);
}

// One track width for every slider, shrunk so the longest slider label still fits.
float SharedSliderTrackWidth(const Canvas& c, std::span<const Row> rows, const Layout& lay,
                             const theme::UiTheme& ui_theme)
{
    constexpr float kMinTrackEm = 3.0F;
    const bool gs = ui_theme.HasGameStyle();
    const float f = lay.font;
    const float label_x = lay.list.x0 + (f * (gs ? kGameCursorInsetFrac : kCursorInsetFrac));
    const float track_x1 =
        lay.list.x1 - (f * kRowInnerPadFrac) - lay.value_col_w - (f * kSliderGapFrac);
    float tw = lay.list.W() * (gs ? kGameSliderFrac : kSliderFrac);
    for (const Row& r : rows)
    {
        if (r.kind == Row::Kind::Value && r.slider)
        {
            tw = std::min(tw, track_x1 - (label_x + MeasureUiText(c, r.label, f, ui_theme).x + f));
        }
    }
    return tw < f * kMinTrackEm ? 0.0F : tw;
}

void MeasureValueColumns(const Canvas& c, std::span<const Row> rows, Layout& lay,
                         const theme::UiTheme& ui_theme)
{
    lay.value_col_w = SharedValueColumnWidth(c, rows, lay, ui_theme);
    lay.slider_track_w = SharedSliderTrackWidth(c, rows, lay, ui_theme);
}

void LayoutRows(const Canvas& c, std::span<const Row> rows, float scroll, Layout& lay,
                bool has_sub_header, const theme::UiTheme& ui_theme)
{
    const bool gs = ui_theme.HasGameStyle();
    const float header_off = has_sub_header ? (lay.font * (gs ? kGameHeaderH : kHeaderH)) : 0.0F;
    const Rect area{lay.list.x0, lay.list.y0 + header_off, lay.list.x1, lay.list.y1};
    float y = area.y0 - scroll;
    lay.content_h = header_off;
    MeasureValueColumns(c, rows, lay, ui_theme);
    for (std::size_t i = 0U; i < rows.size(); ++i)
    {
        const Row& r = rows[i];
        const float h = RowHeight(r, lay.font, gs);
        lay.content_h += h;
        const Rect full{area.x0, y, area.x1, y + h};
        y += h;
        if (full.Overlaps(area))
        {
            lay.rows.push_back(BuildRowBox(c, lay, r, static_cast<int>(i), full, ui_theme));
        }
    }
}

void LayoutDialog(const Canvas& c, const MenuState& st, Layout& lay, const theme::UiTheme& ui_theme)
{
    const float f = lay.font;
    const float dw = std::min(lay.panel.W() * kDialogMaxWidthFrac, f * kDialogWidthFontMult);
    lay.dialog_lines = WrapText(c, st.dialog_text, f, dw - (f * kDialogPadXFrac), ui_theme);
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

    [[nodiscard]] float CenterTextY(float cy, std::string_view s, float sz = 0.0F) const
    {
        const float eff = sz > 0.0F ? sz : font;
        return cy - (MeasureUiText(canvas, s, eff, theme).y * kHalf);
    }
};

void DrawSingleGameTab(const DrawCtx& ctx, const Rect& r, const std::string& name, int idx,
                       bool active, bool tab_focused)
{
    constexpr float kIconHalfPx = 4.0F;
    constexpr float kTabPadPx = 4.0F;
    constexpr float kIconInsetPx = 6.0F;
    constexpr float kIconStepPx = 11.0F;
    DrawGameSubBox(ctx.canvas, r, ctx.theme, ctx.alpha, active && tab_focused, false);
    const int px = GamePixelScale(ctx.canvas);
    const auto sf = static_cast<float>(px);
    const float cy = (r.y0 + r.y1) * kHalf;
    const float icon_x = r.x0 + (sf * kIconInsetPx);
    DrawGameIcon8(ctx.canvas, {icon_x, cy - (kIconHalfPx * sf)},
                  kTabIconIds[static_cast<std::size_t>(idx) % kMaxMenuTabs], px, ctx.theme,
                  ctx.alpha);
    const float tx = icon_x + (kIconStepPx * sf);
    if (active && tab_focused)
    {
        DrawCursorSprite(ctx.canvas, {r.x0 + (sf * kTabPadPx), cy}, ctx.font, ctx.theme, ctx.alpha);
    }
    const std::string fit = FitUiText(
        ctx.canvas, name, ctx.font, std::max(1.0F, r.x1 - tx - (sf * kTabPadPx)), ctx.theme, true);
    const Vec2 t = MeasureUiText(ctx.canvas, fit, ctx.font, ctx.theme, true);
    const Color4 col = active ? ctx.theme.accent : ctx.theme.text_primary;
    DrawUiText(ctx.canvas, Vec2(tx, r.y0 + ((r.H() - t.y) * kHalf)), ctx.font, col, ctx.alpha, fit,
               ctx.theme, true, active);
    ctx.canvas.Note(ProbeKind::Label, "tab", Rect{tx, r.y0, tx + t.x, r.y1});
}

void DrawSingleTab(const DrawCtx& ctx, const Rect& r, const std::string& name, int idx, bool active,
                   bool tab_focused, float text_off)
{
    if (ctx.theme.HasGameStyle())
    {
        DrawSingleGameTab(ctx, r, name, idx, active, tab_focused);
        return;
    }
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
    const bool gs = ctx.theme.HasGameStyle();
    if (gs)
    {
        DrawGameWindow(ctx.canvas, lay.rail, ctx.theme, ctx.alpha, 0);
        const auto sf = static_cast<float>(GamePixelScale(ctx.canvas));
        const float tx = lay.rail.x0 + (sf * 10.0F);
        const float ty = lay.rail.y0 + (sf * 10.0F);
        const std::string fit = FitUiText(
            ctx.canvas, title, f, std::max(1.0F, lay.rail.W() - (sf * 20.0F)), ctx.theme, true);
        DrawUiText(ctx.canvas, Vec2(tx, ty), f, ctx.theme.accent, ctx.alpha, fit, ctx.theme, true);
    }
    else
    {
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
    }
    const float text_off = f * kTabTextOffsetXFrac;
    const int count = std::min(model.tab_count, static_cast<int>(kMaxMenuTabs));
    const bool tab_focused = st.in_tabs && st.sub_view == SubViewKind::None;
    for (int i = 0; i < count; ++i)
    {
        DrawSingleTab(ctx, lay.tabs[static_cast<std::size_t>(i)],
                      model[static_cast<std::size_t>(i)].name, i, i == st.tab, tab_focused,
                      text_off);
    }
}

void DrawHeaderRow(const DrawCtx& ctx, const RowBox& b, const Row& r, float cy)
{
    const float f = ctx.font;
    const float text_x = b.row.x0 + (f * kRowInnerPadFrac);
    const float header_font = ctx.theme.HasGameStyle() ? f : f * kHeaderFontScale;
    DrawUiText(ctx.canvas, Vec2(text_x, ctx.CenterTextY(cy, r.label, header_font)), header_font,
               ctx.theme.accent, ctx.alpha, r.label, ctx.theme, true);
    ctx.canvas.Note(
        ProbeKind::Label, "header",
        Rect{text_x, b.row.y0,
             text_x + MeasureUiText(ctx.canvas, r.label, header_font, ctx.theme, true).x,
             b.row.y1});
    ctx.canvas.Line(Vec2(b.row.x0, b.row.y1 - 1.0F), Vec2(b.row.x1, b.row.y1 - 1.0F),
                    ctx.Col(ctx.theme.border));
}

void DrawValueRow(const DrawCtx& ctx, const RowBox& b, const Row& r, float cy, bool focused)
{
    const int v = r.get ? r.get() : r.min;
    const float mid = (b.arrow_l.x1 + b.arrow_r.x0) * kHalf;
    const std::string vt =
        FitUiText(ctx.canvas, r.ValueText(v), ctx.font, b.arrow_r.x0 - b.arrow_l.x1, ctx.theme);
    const float tw = MeasureUiText(ctx.canvas, vt, ctx.font, ctx.theme, true).x;
    const Color4 val_col =
        (ctx.theme.HasGameStyle() && focused) ? ctx.theme.accent : ctx.theme.text_primary;
    DrawUiText(ctx.canvas, Vec2(mid - (tw * kHalf), ctx.CenterTextY(cy, vt)), ctx.font, val_col,
               ctx.alpha, vt, ctx.theme, true, ctx.theme.HasGameStyle() && focused);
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

void DrawExpanderGlyph(const DrawCtx& ctx, const RowBox& b, const Row& r, float cy, bool focused)
{
    constexpr std::size_t kSymDown = 1U;
    constexpr std::size_t kSymRight = 5U;
    constexpr float kExpPadPx = 2.0F;
    const bool gs = ctx.theme.HasGameStyle();
    if (gs)
    {
        const std::size_t sym = r.expanded ? kSymDown : kSymRight;
        if (sym < ctx.theme.font_symbols.size() && ctx.theme.font_symbols[sym].Valid())
        {
            const machine::SkinUvRect& uv = ctx.theme.font_symbols[sym];
            const auto sf = static_cast<float>(GameFontScale(ctx.canvas, ctx.font));
            const float w = static_cast<float>(uv.width) * sf;
            const float h = static_cast<float>(uv.height) * sf;
            const float x0 = std::floor(b.value.x1 - w - (sf * kExpPadPx));
            const float y0 = std::floor(cy - (h * kHalf) - (focused ? sf : 0.0F));
            ctx.canvas.Image(ctx.theme.skin_tex, {x0, y0, x0 + w, y0 + h}, {uv.u0, uv.v0},
                             {uv.u1, uv.v1}, Color(ctx.theme.accent, ctx.alpha));
            return;
        }
    }
    const char* glyph = r.expanded ? "v" : ">";
    const Vec2 gt = MeasureUiText(ctx.canvas, glyph, ctx.font, ctx.theme, true);
    DrawUiText(ctx.canvas, Vec2(b.value.x1 - gt.x, ctx.CenterTextY(cy, glyph)), ctx.font,
               ctx.theme.accent, ctx.alpha, glyph, ctx.theme, true, gs && focused);
}

void DrawNonValueDetail(const DrawCtx& ctx, const RowBox& b, const Row& r, float cy, bool focused)
{
    if (r.kind == Row::Kind::Expander)
    {
        DrawExpanderGlyph(ctx, b, r, cy, focused);
        return;
    }
    const bool lift = ctx.theme.HasGameStyle() && focused;
    if (r.detail)
    {
        const std::string d = r.detail();
        const Color4 col = lift ? ctx.theme.accent : ctx.theme.text_secondary;
        const float arrow_w = r.kind == Row::Kind::SubView ? ctx.font * kArrowW : 0.0F;
        const float dw = MeasureUiText(ctx.canvas, d, ctx.font, ctx.theme).x;
        const float dx = std::max(b.value.x0, ((b.value.x0 + b.value.x1 - arrow_w) - dw) * kHalf);
        DrawUiText(ctx.canvas, Vec2(dx, ctx.CenterTextY(cy, d)), ctx.font, col, ctx.alpha, d,
                   ctx.theme, false, lift);
        ctx.canvas.Note(ProbeKind::Value, r.label, b.value);
    }
    if (r.kind == Row::Kind::SubView)
    {
        const Rect arrow{b.value.x1 - (ctx.font * kArrowW), b.row.y0, b.value.x1, b.row.y1};
        DrawChevron(ctx.canvas, arrow, 1.0F, false, ctx.font, ctx.theme, ctx.alpha);
    }
}

void DrawGameRowChrome(const DrawCtx& ctx, const RowBox& b, const Row& r, float cy, bool focused)
{
    constexpr float kDivPadPx = 4.0F;
    constexpr float kDivInsetPx = 2.0F;
    constexpr float kRowIconOffPx = 10.0F;
    constexpr float kRowIconHalfPx = 4.0F;
    const int px = GamePixelScale(ctx.canvas);
    const auto sf = static_cast<float>(px);
    DrawGameSubBox(ctx.canvas, b.row.Inset(sf * kHalf), ctx.theme, ctx.alpha, focused, false);
    const bool has_right = r.kind == Row::Kind::Value || r.kind == Row::Kind::SubView ||
                           r.kind == Row::Kind::Expander || (r.detail && !r.detail().empty());
    const float div_x = (b.track.Empty() ? b.value.x0 : b.track.x0) - (sf * kDivPadPx);
    if (has_right && div_x > b.label.x1 + (sf * kDivInsetPx))
    {
        ctx.canvas.Line({div_x, b.row.y0 + (sf * kDivInsetPx)},
                        {div_x, b.row.y1 - (sf * kDivInsetPx)}, ctx.Col(ctx.theme.border), sf);
    }
    DrawGameIcon8(ctx.canvas, {b.label.x0 - (kRowIconOffPx * sf), cy - (kRowIconHalfPx * sf)},
                  RowIconId(r), px, ctx.theme, ctx.alpha);
}

void DrawRowBadge(const DrawCtx& ctx, const RowBox& b, std::string_view label,
                  std::string_view badge, float cy)
{
    if (badge.empty())
    {
        return;
    }
    constexpr float kBadgePadYFrac = 0.18F;
    const float bf = ctx.font * kBadgeFontScale;
    const float bx =
        b.label.x0 + MeasureUiText(ctx.canvas, label, ctx.font, ctx.theme).x + (ctx.font * kHalf);
    const float by = cy - (ctx.canvas.Measure(badge, bf, true).y * kHalf) - (bf * kBadgePadYFrac);
    DrawPillBadge(ctx.canvas, {bx, by}, badge, bf, ctx.theme.card_active, ctx.theme.accent,
                  ctx.alpha);
}

void DrawSingleRow(const DrawCtx& ctx, const RowBox& b, const Row& r, bool focused)
{
    const float cy = (b.row.y0 + b.row.y1) * kHalf;
    if (r.kind == Row::Kind::Header)
    {
        DrawHeaderRow(ctx, b, r, cy);
        return;
    }
    const bool gs = ctx.theme.HasGameStyle();
    if (gs)
    {
        DrawGameRowChrome(ctx, b, r, cy, focused);
    }
    else
    {
        DrawFocusFrame(ctx.canvas, b.row, ctx.theme, ctx.alpha, ctx.radius, focused);
    }
    if (focused)
    {
        constexpr float kCursorOffPx = 11.0F;
        const float cursor_x =
            gs ? (b.label.x0 - (kCursorOffPx * static_cast<float>(GamePixelScale(ctx.canvas))))
               : b.label.x0;
        DrawCursorSprite(ctx.canvas, {cursor_x, cy}, ctx.font, ctx.theme, ctx.alpha);
    }
    const std::string label = FitUiText(ctx.canvas, r.label, ctx.font, b.label.W(), ctx.theme);
    const Color4 lbl_col = (gs && focused) ? ctx.theme.accent : ctx.theme.text_primary;
    DrawUiText(ctx.canvas, Vec2(b.label.x0, ctx.CenterTextY(cy, label)), ctx.font, lbl_col,
               ctx.alpha, label, ctx.theme, false, gs && focused);
    ctx.canvas.Note(ProbeKind::Label, r.label, b.label);
    DrawRowBadge(ctx, b, label, r.badge, cy);
    if (r.kind == Row::Kind::Value)
    {
        DrawValueRow(ctx, b, r, cy, focused);
    }
    else
    {
        DrawNonValueDetail(ctx, b, r, cy, focused);
    }
}

float ActiveMenuScroll(const Model& model, const MenuState& st) noexcept
{
    if (st.sub_view != SubViewKind::None)
    {
        return st.sub_scroll;
    }
    const int tab = std::clamp(st.tab, 0, std::max(1, model.tab_count) - 1);
    return st.scroll[static_cast<std::size_t>(tab)];
}

void DrawRows(const DrawCtx& ctx, const Layout& lay, const Model& model, const MenuState& st)
{
    const std::span<const Row> rows = ActiveRowSpan(model, st);
    const bool is_sub = st.sub_view != SubViewKind::None && st.sub_view != SubViewKind::SaveStates;
    if (is_sub && !model.sub_title.empty())
    {
        const float hdr_f = ctx.theme.HasGameStyle() ? ctx.font : (ctx.font * kHeaderFontScale);
        DrawUiText(ctx.canvas, {lay.list.x0 + (ctx.font * kRowInnerPadFrac), lay.list.y0}, hdr_f,
                   ctx.theme.accent, ctx.alpha, model.sub_title, ctx.theme, true);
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
    if (ctx.theme.HasGameStyle() && !lay.scrollbar.Empty())
    {
        DrawGameScrollbar(ctx.canvas, lay.scrollbar, ActiveMenuScroll(model, st), lay.list.H(),
                          lay.content_h, ctx.theme, ctx.alpha);
    }
}

std::string SaveSlotSubLabel(const SaveGridSlot& s)
{
    if (s.corrupted)
    {
        return "Unreadable";
    }
    return s.occupied ? s.timestamp : "Empty";
}

void DrawSaveCardBackdrop(const DrawCtx& ctx, const Rect& card, const SaveGridSlot& s,
                          const Rect& thumb, bool focused)
{
    const bool gs = ctx.theme.HasGameStyle();
    if (gs)
    {
        DrawGameSubBox(ctx.canvas, card, ctx.theme, ctx.alpha, focused, false);
    }
    else
    {
        ctx.canvas.Fill(card, ctx.Col(focused ? ctx.theme.card_active : ctx.theme.card),
                        ctx.radius);
        DrawFocusFrame(ctx.canvas, card, ctx.theme, ctx.alpha, ctx.radius, focused);
    }
    if (s.thumbnail != nullptr && s.occupied)
    {
        ctx.canvas.Image(s.thumbnail, thumb);
    }
    else
    {
        ctx.canvas.Fill(thumb, ctx.Col(ctx.theme.rail), gs ? 0.0F : (ctx.radius * kHalf));
    }
}

void DrawSaveCard(const DrawCtx& ctx, const Rect& card, const SaveGridSlot& s, bool focused)
{
    constexpr float kSaveCursorGapPx = 2.0F;
    constexpr float kSaveTextIndentPx = 24.0F;
    constexpr float kSaveCardPadPx = 4.0F;
    const float f = ctx.font;
    const bool gs = ctx.theme.HasGameStyle();
    const auto sf = static_cast<float>(GamePixelScale(ctx.canvas));
    const float pad = gs ? (sf * kSaveCardPadPx) : (f * kHalf);
    const Rect thumb{card.x0 + pad, card.y0 + pad, card.x1 - pad,
                     card.y0 + (card.H() * (gs ? kGameSaveThumbRatio : kSaveThumbRatio))};
    DrawSaveCardBackdrop(ctx, card, s, thumb, focused);
    const std::string title = "Slot " + std::to_string(s.slot);
    const std::string sub = SaveSlotSubLabel(s);
    const float title_f = gs ? f : (f * kHelpFontScale);
    const float sub_f =
        gs ? static_cast<float>(std::max(1, GamePixelScale(ctx.canvas) - 1)) * kGameGlyphBaseH
           : (f * kBadgeFontScale);
    const float ty = thumb.y1 + (pad * kHalf);
    const float text_x = gs ? (card.x0 + pad + (kSaveTextIndentPx * sf)) : (card.x0 + pad);
    const float title_h = MeasureUiText(ctx.canvas, title, title_f, ctx.theme, true).y;
    const Color4 title_col = (gs && focused) ? ctx.theme.accent : ctx.theme.text_primary;
    DrawUiText(ctx.canvas, {text_x, ty}, title_f, title_col, ctx.alpha, title, ctx.theme, true,
               gs && focused);
    const std::string fit_sub =
        FitUiText(ctx.canvas, sub, sub_f, std::max(1.0F, card.x1 - text_x - pad), ctx.theme);
    const Color4 sub_col = s.occupied ? ctx.theme.text_secondary : ctx.theme.text_muted;
    DrawUiText(ctx.canvas, {text_x, ty + title_h}, sub_f, sub_col, ctx.alpha, fit_sub, ctx.theme);
    if (gs && focused)
    {
        DrawCursorSprite(ctx.canvas, {text_x - (kSaveCursorGapPx * sf), ty + (title_h * kHalf)}, f,
                         ctx.theme, ctx.alpha);
    }
    ctx.canvas.Note(ProbeKind::Label, title, card);
}

void DrawButtonBox(const DrawCtx& ctx, const Rect& r, bool sel)
{
    if (ctx.theme.HasGameStyle())
    {
        DrawGameSubBox(ctx.canvas, r, ctx.theme, ctx.alpha, sel, false);
        return;
    }
    ctx.canvas.Fill(r, ctx.Col(sel ? ctx.theme.card_active : ctx.theme.card), ctx.radius);
    ctx.canvas.Border(r, ctx.Col(sel ? ctx.theme.accent : ctx.theme.border),
                      sel ? ctx.canvas.Px(kFocusBorderPx) : 1.0F, ctx.radius);
}

void DrawSaveGrid(const DrawCtx& ctx, const Layout& lay, const Model& model, const MenuState& st)
{
    const float f = ctx.font;
    const bool gs = ctx.theme.HasGameStyle();
    for (std::size_t i = 0U; i < kSaveActionCount; ++i)
    {
        const Rect& br = lay.save_action_btns[i];
        const bool sel = std::cmp_equal(i, st.save_action);
        DrawButtonBox(ctx, br, sel);
        const Vec2 ts = MeasureUiText(ctx.canvas, kSaveActionNames[i], f, ctx.theme, true);
        DrawUiText(ctx.canvas,
                   {br.x0 + ((br.W() - ts.x) * kHalf), br.y0 + ((br.H() - ts.y) * kHalf)}, f,
                   sel ? ctx.theme.accent : ctx.theme.text_secondary, ctx.alpha,
                   kSaveActionNames[i], ctx.theme, true, gs && sel);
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
    const bool gs = ctx.theme.HasGameStyle();
    const float hf = gs ? ctx.font : (ctx.font * kHelpFontScale);
    const std::string raw = FocusedHelpText(model, st);
    if (gs)
    {
        DrawGameSubBox(ctx.canvas, lay.help_bar, ctx.theme, ctx.alpha, false, false);
        const auto sf = static_cast<float>(GamePixelScale(ctx.canvas));
        const float pad_x = sf * 8.0F;
        const std::string fit = FitUiText(
            ctx.canvas, raw, hf, std::max(1.0F, lay.help_bar.W() - (pad_x * kDouble)), ctx.theme);
        const float ty =
            lay.help_bar.y0 +
            ((lay.help_bar.H() - MeasureUiText(ctx.canvas, fit, hf, ctx.theme).y) * kHalf);
        DrawUiText(ctx.canvas, {lay.help_bar.x0 + pad_x, ty}, hf, ctx.theme.text_primary, ctx.alpha,
                   fit, ctx.theme);
        ctx.canvas.Note(ProbeKind::Region, "help-bar", lay.help_bar);
        return;
    }
    ctx.canvas.Line({lay.help_bar.x0, lay.help_bar.y0}, {lay.help_bar.x1, lay.help_bar.y0},
                    ctx.Col(ctx.theme.border));
    const std::string fit = ctx.canvas.Fit(raw, hf, lay.help_bar.W());
    const float ty = lay.help_bar.y0 + ((lay.help_bar.H() - ctx.canvas.Measure(fit, hf).y) * kHalf);
    ctx.canvas.Text({lay.help_bar.x0, ty}, hf, ctx.Col(ctx.theme.text_secondary), fit);
    ctx.canvas.Note(ProbeKind::Region, "help-bar", lay.help_bar);
}

void DrawDialog(const DrawCtx& ctx, const Layout& lay, const MenuState& st)
{
    constexpr float kDialogCursorFrac = 0.4F;
    const float f = ctx.font;
    const bool gs = ctx.theme.HasGameStyle();
    ctx.canvas.Fill(lay.panel, ctx.Col(Color4(0.0F, 0.0F, 0.0F, kDialogScrimAlpha)),
                    gs ? 0.0F : ctx.radius);
    if (gs)
    {
        DrawGameSubBox(ctx.canvas, lay.dialog, ctx.theme, ctx.alpha, false, true);
    }
    else
    {
        DrawThemedPanel(ctx.canvas, lay.dialog, ctx.theme, ctx.alpha, ctx.radius);
    }
    ctx.canvas.Note(ProbeKind::Region, "dialog", lay.dialog);
    float y = lay.dialog.y0 + f;
    for (const std::string& line : lay.dialog_lines)
    {
        DrawUiText(ctx.canvas, Vec2(lay.dialog.x0 + f, y), f, ctx.theme.text_primary, ctx.alpha,
                   line, ctx.theme);
        y += f * kDialogLineHeightFrac;
    }
    static constexpr std::array<const char*, 2> kButtons = {"Cancel", "Confirm"};
    for (int i = 0; i < 2; ++i)
    {
        const Rect& r = lay.dialog_btn[static_cast<std::size_t>(i)];
        const bool sel = st.dialog_btn == i;
        DrawButtonBox(ctx, r, sel);
        if (gs && sel)
        {
            DrawCursorSprite(ctx.canvas, {r.x0 + (f * kDialogCursorFrac), (r.y0 + r.y1) * kHalf}, f,
                             ctx.theme, ctx.alpha);
        }
        const Vec2 t =
            MeasureUiText(ctx.canvas, kButtons[static_cast<std::size_t>(i)], f, ctx.theme, true);
        DrawUiText(ctx.canvas, Vec2(r.x0 + ((r.W() - t.x) * kHalf), r.y0 + ((r.H() - t.y) * kHalf)),
                   f, i == 1 ? ctx.theme.danger : ctx.theme.text_primary, ctx.alpha,
                   kButtons[static_cast<std::size_t>(i)], ctx.theme, true, gs && sel);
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

Layout ComputeLayout(const Canvas& c, const Model& model, const MenuState& st,
                     const theme::UiTheme& ui_theme)
{
    Layout lay;
    LayoutPanels(c, model, lay, ui_theme);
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
        LayoutRows(c, ActiveRowSpan(model, st), scroll, lay, has_sub_hdr, ui_theme);
    }
    if (st.dialog)
    {
        LayoutDialog(c, st, lay, ui_theme);
    }
    lay.focused_rect = ResolveFocusedRect(lay, st);
    return lay;
}

Result Update(const Canvas& c, Model& model, MenuState& st, NavMask fired, const Mouse& mouse,
              const theme::UiTheme& ui_theme, machine::SkinSfxId* sfx_out)
{
    ClampFocus(st, model);
    const Layout lay = ComputeLayout(c, model, st, ui_theme);
    Result res = HandleMouse(lay, model, st, mouse, sfx_out);
    const Result nav = Navigate(model, st, fired, sfx_out);
    if (nav != Result::None)
    {
        res = nav;
    }
    ClampFocus(st, model);
    if (fired != 0U)
    {
        KeepFocusVisible(ComputeLayout(c, model, st, ui_theme), model, st, ui_theme.HasGameStyle());
    }
    if (st.sub_view != SubViewKind::SaveStates)
    {
        float& scroll = ActiveScrollRef(st);
        scroll = std::clamp(scroll, 0.0F, std::max(0.0F, lay.content_h - lay.list.H()));
    }
    return res;
}

void DrawMenuFooter(const DrawCtx& ctx, const Layout& lay, const MenuState& st, Device device,
                    const Keybindings& bindings)
{
    constexpr float kFooterPadPx = 8.0F;
    std::span<const HintSpec> hints(kMenuHints);
    if (st.sub_view == SubViewKind::SaveStates)
    {
        hints = kSaveGridHints;
    }
    else if (st.sub_view != SubViewKind::None)
    {
        hints = kSubViewHints;
    }
    Rect footer_inner = lay.footer;
    const bool gs = ctx.theme.HasGameStyle();
    if (gs)
    {
        DrawGameSubBox(ctx.canvas, lay.footer, ctx.theme, ctx.alpha, false, false);
        const auto sf = static_cast<float>(GamePixelScale(ctx.canvas));
        footer_inner = {lay.footer.x0 + (sf * kFooterPadPx), lay.footer.y0,
                        lay.footer.x1 - (sf * kFooterPadPx), lay.footer.y1};
    }
    DrawHints(ctx.canvas, footer_inner, gs ? lay.font : (lay.font * kFooterFontScale), hints,
              bindings, device, true, &ctx.theme);
    ctx.canvas.Note(ProbeKind::Region, "menu-footer", lay.footer);
}

void Draw(const Canvas& c, const Model& model, const MenuState& st, Device device,
          const Keybindings& bindings, float alpha, std::string_view title,
          const theme::UiTheme& ui_theme)
{
    constexpr float kGameOpenCutoff = 0.85F;
    const Layout lay = ComputeLayout(c, model, st, ui_theme);
    const DrawCtx ctx{c, ui_theme, lay.font, lay.font * kRadiusFrac, alpha};
    const bool gs = ui_theme.HasGameStyle();
    c.Fill(c.Frame().Window(),
           ctx.Col(Color4(0.0F, 0.0F, 0.0F, gs ? kGameScrimAlpha : kScrimAlpha)));
    c.Note(ProbeKind::Region, "menu", lay.panel);
    if (gs)
    {
        DrawGameWindow(c, lay.list_frame, ui_theme, alpha, 0);
        if (alpha < kGameOpenCutoff)
        {
            DrawGameWindow(c, lay.rail, ui_theme, alpha, 0);
            return;
        }
    }
    else
    {
        DrawThemedPanel(c, lay.panel, ui_theme, alpha, ctx.radius);
    }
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
    DrawMenuFooter(ctx, lay, st, device, bindings);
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
    Row r = Action(std::move(label), std::move(toggle), {}, {}, std::move(help));
    r.kind = Row::Kind::Expander;
    r.expanded = expanded;
    return r;
}

Row SubViewRow(std::string label, std::function<void()> open, std::function<std::string()> detail,
               std::string help)
{
    Row r = Action(std::move(label), std::move(open), std::move(detail), {}, std::move(help));
    r.kind = Row::Kind::SubView;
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
