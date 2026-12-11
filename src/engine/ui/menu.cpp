#include "engine/ui/menu.h"

#include "core/math.h"
#include "engine/keybindings.h"
#include "engine/ui/canvas.h"
#include "engine/ui/draw_backend.h"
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
constexpr float kArrowW = 1.5F;
constexpr float kHalf = 0.5F;
constexpr float kDouble = 2.0F;
constexpr float kPanelMarginPx = 14.0F;
constexpr float kPanelPadPx = 14.0F;
constexpr float kPanelMaxWidthPx = 1040.0F;
constexpr int kWheelScrollRows = 3;
constexpr float kRowBoundaryEpsilon = 0.01F;
constexpr float kFooterHeightFrac = 1.7F;
constexpr float kHelpHeightFrac = 1.55F;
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
constexpr float kRadiusFrac = 0.45F;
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
constexpr std::size_t kSaveActionCount = 3U;

struct StyleMetrics
{
    float row_h;
    float header_h;
    float tab_step;
    float tab_h;
    float title_h;
    float cursor_inset;
    float slider_frac;
    float scrim_alpha;
    float save_thumb_ratio;
    float rail_pad_frac;
    float rail_max_frac;
    float help_font_scale;
    float footer_font_scale;
    float header_font_scale;
};

constexpr StyleMetrics kGameMetrics = {1.65F, 1.35F, 1.9F, 1.7F,  1.65F, 2.15F, 0.24F,
                                       0.42F, 0.52F, 3.2F, 0.30F, 1.0F,  1.0F,  1.0F};
constexpr StyleMetrics kModernMetrics = {2.4F,
                                         1.85F,
                                         2.5F,
                                         2.3F,
                                         2.2F,
                                         2.45F,
                                         0.30F,
                                         0.55F,
                                         0.58F,
                                         2.4F,
                                         1.0F,
                                         kHelpFontScale,
                                         kFooterFontScale,
                                         kHeaderFontScale};

const StyleMetrics& MetricsFor(bool game_style) noexcept
{
    return game_style ? kGameMetrics : kModernMetrics;
}

constexpr std::array<const char*, kSaveActionCount> kSaveActionNames = {"Load", "Save", "Delete"};
constexpr std::array<const char*, kSaveActionCount> kSaveActionHelps = {
    "Load the selected save state slot.",
    "Overwrite the selected save state slot with the current game.",
    "Delete the selected save state slot (asks for confirmation).",
};
constexpr std::array<std::size_t, kMaxMenuTabs> kTabIconIds = {6U, 10U, 15U, 8U, 14U};

Rect ClipRect(const Rect& r, const Rect& to) noexcept
{
    return {std::max(r.x0, to.x0), std::max(r.y0, to.y0), std::min(r.x1, to.x1),
            std::min(r.y1, to.y1)};
}

float RowHeight(const Row& r, float f, bool game_style) noexcept
{
    const StyleMetrics& sm = MetricsFor(game_style);
    return (r.kind == Row::Kind::Header ? sm.header_h : sm.row_h) * f;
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
    const int tab = core::Clamp(st.tab, 0, std::max(1, model.tab_count) - 1);
    return model[static_cast<std::size_t>(tab)].rows;
}

int& ActiveFocusRef(MenuState& st) noexcept
{
    return st.sub_view != SubViewKind::None ? st.sub_focus
                                            : st.focus[static_cast<std::size_t>(st.tab)];
}

float& ActiveScrollRef(MenuState& st) noexcept
{
    return st.sub_view != SubViewKind::None ? st.sub_scroll
                                            : st.scroll[static_cast<std::size_t>(st.tab)];
}

int ActiveFocusIndex(const MenuState& st) noexcept
{
    return st.sub_view != SubViewKind::None ? st.sub_focus
                                            : st.focus[static_cast<std::size_t>(st.tab)];
}

float ActiveMenuScroll(const Model& model, const MenuState& st) noexcept
{
    if (st.sub_view != SubViewKind::None)
    {
        return st.sub_scroll;
    }
    return st
        .scroll[static_cast<std::size_t>(core::Clamp(st.tab, 0, std::max(1, model.tab_count) - 1))];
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
            lines.push_back(std::move(line));
            line = std::move(word);
        }
        else
        {
            line = std::move(next);
        }
    }
    if (!line.empty())
    {
        lines.push_back(std::move(line));
    }
    return lines;
}

bool HasNav(NavMask fired, NavKey k) noexcept
{
    return (fired & Bit(k)) != 0U;
}

int NavDelta(NavMask fired, NavKey neg, NavKey pos) noexcept
{
    return (HasNav(fired, pos) ? 1 : 0) - (HasNav(fired, neg) ? 1 : 0);
}

void EmitSfx(machine::SkinSfxId* sfx_out, machine::SkinSfxId id) noexcept
{
    if (sfx_out != nullptr)
    {
        *sfx_out = id;
    }
}

void OpenDialog(MenuState& st, std::string text, std::function<void()> run,
                machine::SkinSfxId* sfx_out)
{
    st.dialog = true;
    st.dialog_btn = 0;
    st.dialog_text = std::move(text);
    st.dialog_run = std::move(run);
    EmitSfx(sfx_out, machine::SkinSfxId::Open);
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
        r.set(cur >= r.max ? r.min : core::Clamp(cur + r.step, r.min, r.max));
        EmitSfx(sfx_out, machine::SkinSfxId::Toggle);
        return Result::Changed;
    }
    if (!r.run)
    {
        return Result::None;
    }
    if (!r.confirm.empty())
    {
        OpenDialog(st, r.confirm, r.run, sfx_out);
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
    const int next = core::Clamp(cur + (dir * r.step), r.min, r.max);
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
    const int max_tab = core::Clamp(model.tab_count, 1, static_cast<int>(kMaxMenuTabs)) - 1;
    st.tab = core::Clamp(st.tab, 0, max_tab);
    if (st.sub_view == SubViewKind::SaveStates)
    {
        st.sub_focus = core::Clamp(st.sub_focus, 0, static_cast<int>(kSaveGridSlots) - 1);
        st.save_action = core::Clamp(st.save_action, 0, static_cast<int>(kSaveActionCount) - 1);
        return;
    }
    const std::span<const Row> rows = ActiveRows(model, st);
    int& focus = ActiveFocusRef(st);
    if (rows.empty())
    {
        focus = 0;
        return;
    }
    focus = core::Clamp(focus, 0, static_cast<int>(rows.size()) - 1);
    if (!rows[static_cast<std::size_t>(focus)].Focusable())
    {
        focus = FirstFocusable(rows);
    }
}

bool SwitchTab(MenuState& st, const Model& model, int to)
{
    const int prev = st.tab;
    const int max_tab = core::Clamp(model.tab_count, 1, static_cast<int>(kMaxMenuTabs)) - 1;
    st.tab = core::Clamp(to, 0, max_tab);
    st.editing_slider = false;
    ClampFocus(st, model);
    return st.tab != prev;
}

void KeepFocusVisible(const Layout& lay, const Model& model, MenuState& st, bool game_style)
{
    if (st.sub_view == SubViewKind::SaveStates)
    {
        return;
    }
    const std::span<const Row> rows = ActiveRows(model, st);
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
    else if (y + h > scroll + lay.row_area.H())
    {
        // Advance only by complete rows until the focused row fits.
        float top = 0.0F;
        for (int i = 0; i < focus && top + lay.row_area.H() < y + h; ++i)
        {
            top += RowHeight(rows[static_cast<std::size_t>(i)], lay.font, game_style);
        }
        scroll = top;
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
    if (st.save_action == 2)
    {
        OpenDialog(
            st, "Delete Save State Slot " + std::to_string(slot) + "?",
            [fn = model.save_grid_run, slot]() { fn(slot, 2); }, sfx_out);
        return Result::None;
    }
    model.save_grid_run(slot, st.save_action);
    EmitSfx(sfx_out, machine::SkinSfxId::Decide);
    return Result::Changed;
}

Result NavigateSaveGrid(const Model& model, MenuState& st, NavMask fired,
                        machine::SkinSfxId* sfx_out)
{
    const int prev = st.sub_focus;
    const int cols = static_cast<int>(kSaveGridCols);
    const int next_col = core::Clamp(
        (st.sub_focus % cols) + NavDelta(fired, NavKey::Left, NavKey::Right), 0, cols - 1);
    const int next_row =
        core::Clamp((st.sub_focus / cols) + NavDelta(fired, NavKey::Up, NavKey::Down), 0,
                    static_cast<int>(kSaveGridRows) - 1);
    st.sub_focus = (next_row * cols) + next_col;
    if (st.sub_focus != prev)
    {
        EmitSfx(sfx_out, machine::SkinSfxId::Move);
    }
    if (const int act_dir = NavDelta(fired, NavKey::TabPrev, NavKey::TabNext); act_dir != 0)
    {
        const int next_act =
            core::Clamp(st.save_action + act_dir, 0, static_cast<int>(kSaveActionCount) - 1);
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
    return HasNav(fired, NavKey::Confirm) ? RunSaveGridAction(model, st, sfx_out) : Result::None;
}

Result HandleBackAction(MenuState& st, machine::SkinSfxId* sfx_out) noexcept
{
    EmitSfx(sfx_out, machine::SkinSfxId::Cancel);
    if (st.editing_slider)
    {
        st.editing_slider = false;
        return Result::None;
    }
    if (st.sub_view != SubViewKind::None)
    {
        st.sub_view = SubViewKind::None;
        return Result::None;
    }
    return Result::Close;
}

void MoveRowFocus(std::span<const Row> rows, MenuState& st, NavMask fired,
                  machine::SkinSfxId* sfx_out)
{
    const int dir = NavDelta(fired, NavKey::Up, NavKey::Down);
    if (dir == 0)
    {
        return;
    }
    int& focus = ActiveFocusRef(st);
    if (const int next = StepFocusable(rows, focus, dir); next != focus)
    {
        focus = next;
        st.editing_slider = false;
        EmitSfx(sfx_out, machine::SkinSfxId::Move);
    }
}

Result ConfirmRow(Row& row, MenuState& st, machine::SkinSfxId* sfx_out)
{
    if (!row.slider)
    {
        return ActivateRow(row, st, sfx_out);
    }
    st.editing_slider = !st.editing_slider;
    EmitSfx(sfx_out, machine::SkinSfxId::Confirm);
    return Result::None;
}

Result NavigateRowList(Model& model, MenuState& st, NavMask fired, machine::SkinSfxId* sfx_out)
{
    std::vector<Row>& rows = ActiveRows(model, st);
    if (rows.empty())
    {
        return HasNav(fired, NavKey::Back) ? HandleBackAction(st, sfx_out) : Result::None;
    }
    MoveRowFocus(rows, st, fired, sfx_out);
    Row& row = rows[static_cast<std::size_t>(ActiveFocusRef(st))];
    Result res = Result::None;
    const int h_dir = NavDelta(fired, NavKey::Left, NavKey::Right);
    if (h_dir != 0 && row.kind == Row::Kind::Value && (!row.slider || st.editing_slider))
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
        res = ConfirmRow(row, st, sfx_out);
    }
    return HasNav(fired, NavKey::Back) ? HandleBackAction(st, sfx_out) : res;
}

Result NavigateTabs(Model& model, MenuState& st, NavMask fired, machine::SkinSfxId* sfx_out)
{
    if (const int dir = NavDelta(fired, NavKey::Up, NavKey::Down);
        dir != 0 && SwitchTab(st, model, st.tab + dir))
    {
        EmitSfx(sfx_out, machine::SkinSfxId::Move);
    }
    if (HasNav(fired, NavKey::Right) || HasNav(fired, NavKey::Confirm))
    {
        st.in_tabs = false;
        EmitSfx(sfx_out, machine::SkinSfxId::Confirm);
    }
    return HasNav(fired, NavKey::Back) ? HandleBackAction(st, sfx_out) : Result::None;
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
        if (const int tab_dir = NavDelta(fired, NavKey::TabPrev, NavKey::TabNext); tab_dir != 0)
        {
            if (SwitchTab(st, model, st.tab + tab_dir))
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
        if (row.slider && row.get && row.set && !b.track.Empty() && b.track.Contains(pos))
        {
            const float t = core::Clamp((pos.x - b.track.x0) / b.track.W(), 0.0F, 1.0F);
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
        if (lay.save_cards[i].Contains(m.pos) && (moved || m.clicked))
        {
            st.sub_focus = static_cast<int>(i);
            return m.clicked ? RunSaveGridAction(model, st, sfx_out) : Result::None;
        }
    }
    return Result::None;
}

Result HandleRowsMouse(const Layout& lay, Model& model, MenuState& st, const Mouse& m, bool moved,
                       machine::SkinSfxId* sfx_out)
{
    std::vector<Row>& rows = ActiveRows(model, st);
    for (const RowBox& b : lay.rows)
    {
        if (!b.row.Contains(m.pos) || (!moved && !m.clicked) ||
            std::cmp_greater_equal(b.index, rows.size()) ||
            !rows[static_cast<std::size_t>(b.index)].Focusable())
        {
            continue;
        }
        st.in_tabs = false;
        if (ActiveFocusRef(st) != b.index)
        {
            st.editing_slider = false;
        }
        ActiveFocusRef(st) = b.index;
        return m.clicked ? ClickRow(rows[static_cast<std::size_t>(b.index)], b, st, m.pos, sfx_out)
                         : Result::None;
    }
    return Result::None;
}

Result HandleDialogMouse(const Layout& lay, Model& model, MenuState& st, const Mouse& m,
                         machine::SkinSfxId* sfx_out)
{
    for (int i = 0; m.clicked && i < 2; ++i)
    {
        if (lay.dialog_btn[static_cast<std::size_t>(i)].Contains(m.pos))
        {
            st.dialog_btn = i;
            return Navigate(model, st, Bit(NavKey::Confirm), sfx_out);
        }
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

void ScrollRowsByWheel(Model& model, MenuState& st, float wheel)
{
    st.editing_slider = false;
    st.in_tabs = false;
    int& focus = ActiveFocusRef(st);
    const int dir = wheel > 0.0F ? -1 : 1;
    for (int i = 0; i < kWheelScrollRows; ++i)
    {
        focus = StepFocusable(ActiveRows(model, st), focus, dir);
    }
}

bool MouseRequestsBack(const Layout& lay, const Mouse& m)
{
    return m.right_clicked || (m.clicked && m.pos.x >= 0.0F && !lay.panel.Contains(m.pos));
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
    if (MouseRequestsBack(lay, m))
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
    if (lay.row_area.Contains(m.pos) && m.wheel != 0.0F)
    {
        ScrollRowsByWheel(model, st, m.wheel);
        return Result::None;
    }
    return HandleRowsMouse(lay, model, st, m, moved, sfx_out);
}

void LayoutPanelRegions(Layout& lay, bool gs, float sf, float f, float rail_w, float frame_inset,
                        float pad)
{
    constexpr float kGameScrollGapPx = 3.0F;
    constexpr float kBarPadPx = 10.0F;
    const float gap = gs ? std::max(sf * 4.0F, 6.0F) : pad;
    if (gs)
    {
        const float bar_h = f + (sf * kBarPadPx);
        lay.help_bar = {lay.panel.x0, lay.panel.y0, lay.panel.x1, lay.panel.y0 + bar_h};
        lay.footer = {lay.panel.x0, lay.panel.y1 - bar_h, lay.panel.x1, lay.panel.y1};
        lay.rail = {lay.panel.x0, lay.help_bar.y1 + gap, lay.panel.x0 + rail_w,
                    lay.footer.y0 - gap};
        lay.list_frame = {lay.rail.x1 + gap, lay.rail.y0, lay.panel.x1, lay.rail.y1};
        const float inner = frame_inset + (sf * kDouble);
        lay.scrollbar = {lay.list_frame.x1 - inner - frame_inset, lay.list_frame.y0 + inner,
                         lay.list_frame.x1 - inner, lay.list_frame.y1 - inner};
        lay.list = {lay.list_frame.x0 + inner, lay.list_frame.y0 + inner,
                    lay.scrollbar.x0 - (sf * kGameScrollGapPx), lay.list_frame.y1 - inner};
        return;
    }
    lay.footer = {lay.panel.x0 + pad, lay.panel.y1 - pad - (f * kFooterHeightFrac),
                  lay.panel.x1 - pad, lay.panel.y1 - pad};
    lay.help_bar = {lay.panel.x0 + pad, lay.footer.y0 - (f * kHelpHeightFrac) - (pad * kHalf),
                    lay.panel.x1 - pad, lay.footer.y0 - (pad * kHalf)};
    lay.rail = {lay.panel.x0 + pad, lay.panel.y0 + pad, lay.panel.x0 + pad + rail_w,
                lay.help_bar.y0 - (pad * kHalf)};
    lay.list = {lay.rail.x1 + pad, lay.rail.y0, lay.panel.x1 - pad, lay.rail.y1};
    lay.list_frame = lay.list;
}

void LayoutPanels(const Canvas& c, const Model& model, Layout& lay, const theme::UiTheme& ui_theme)
{
    constexpr float kFrameInsetPx = 8.0F;
    const bool gs = ui_theme.HasGameStyle();
    const StyleMetrics& sm = MetricsFor(gs);
    const UiFrame& fr = c.Frame();
    const auto sf = static_cast<float>(GamePixelScale(c));
    const float f = gs ? (kGameGlyphBaseH * sf) : c.Px(kFont);
    lay.font = f;
    const float m = gs ? std::floor(c.Px(kPanelMarginPx)) : c.Px(kPanelMarginPx);
    const float pw = std::min(fr.size.x - (kDouble * m), c.Px(kPanelMaxWidthPx));
    const float px0 = gs ? std::floor((fr.size.x - pw) * kHalf) : ((fr.size.x - pw) * kHalf);
    lay.panel = {px0, m, px0 + pw, fr.size.y - m};
    const int count = std::min(model.tab_count, static_cast<int>(kMaxMenuTabs));
    float rail_w = gs ? MeasureUiText(c, "Controls", f, ui_theme, true).x : 0.0F;
    for (int i = 0; i < count; ++i)
    {
        rail_w = std::max(
            rail_w, MeasureUiText(c, model[static_cast<std::size_t>(i)].name, f, ui_theme, true).x);
    }
    const float frame_inset = gs ? (sf * kFrameInsetPx) : 0.0F;
    rail_w = std::min(rail_w + (f * sm.rail_pad_frac) + (frame_inset * kDouble),
                      lay.panel.W() * sm.rail_max_frac);
    LayoutPanelRegions(lay, gs, sf, f, rail_w, frame_inset, c.Px(kPanelPadPx));
    const float tab_inset = gs ? (frame_inset + (sf * kDouble)) : 0.0F;
    for (int i = 0; i < count; ++i)
    {
        const float y =
            lay.rail.y0 + tab_inset + (f * sm.title_h) + (static_cast<float>(i) * f * sm.tab_step);
        lay.tabs[static_cast<std::size_t>(i)] = {lay.rail.x0 + tab_inset, y,
                                                 lay.rail.x1 - tab_inset, y + (f * sm.tab_h)};
    }
}

constexpr float kSliderGapFrac = 0.6F;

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
    const StyleMetrics& sm = MetricsFor(ui_theme.HasGameStyle());
    const float left_x = full.x0 + (f * sm.cursor_inset);
    RowBox b;
    b.index = index;
    b.row = ClipRect(full, lay.list);
    if (r.kind == Row::Kind::Header)
    {
        return b;
    }
    const float text_w = ValueTextWidth(c, r, f, ui_theme);
    const float vx1 = full.x1 - (f * kRowInnerPadFrac);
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
    b.label = ClipRect({left_x, full.y0,
                        core::Clamp(left_x + MeasureUiText(c, r.label, f, ui_theme).x, left_x, lim),
                        full.y1},
                       lay.list);
    return b;
}

void LayoutSaveGrid(Layout& lay)
{
    const float f = lay.font;
    const float gap = f * kSaveGridGapFrac;
    const float bar_h = f * kSaveBarHeightFrac;
    const float btn_w = (lay.list.W() - (gap * static_cast<float>(kSaveActionCount - 1U))) /
                        static_cast<float>(kSaveActionCount);
    for (std::size_t i = 0U; i < kSaveActionCount; ++i)
    {
        const float x = lay.list.x0 + (static_cast<float>(i) * (btn_w + gap));
        lay.save_action_btns[i] = {x, lay.list.y0, x + btn_w, lay.list.y0 + bar_h};
    }
    const float grid_y0 = lay.list.y0 + bar_h + gap;
    const float cell_w = (lay.list.W() - (gap * static_cast<float>(kSaveGridCols - 1U))) /
                         static_cast<float>(kSaveGridCols);
    const float cell_h =
        (std::max(1.0F, lay.list.y1 - grid_y0) - (gap * static_cast<float>(kSaveGridRows - 1U))) /
        static_cast<float>(kSaveGridRows);
    for (std::size_t idx = 0U; idx < kSaveGridSlots; ++idx)
    {
        const std::size_t col = idx % kSaveGridCols;
        const std::size_t row = idx / kSaveGridCols;
        const float x = lay.list.x0 + (static_cast<float>(col) * (cell_w + gap));
        const float y = grid_y0 + (static_cast<float>(row) * (cell_h + gap));
        lay.save_cards[idx] = {x, y, x + cell_w, y + cell_h};
    }
}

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

float SharedSliderTrackWidth(const Canvas& c, std::span<const Row> rows, const Layout& lay,
                             const theme::UiTheme& ui_theme)
{
    constexpr float kMinTrackEm = 3.0F;
    const StyleMetrics& sm = MetricsFor(ui_theme.HasGameStyle());
    const float f = lay.font;
    const float label_x = lay.list.x0 + (f * sm.cursor_inset);
    const float track_x1 =
        lay.list.x1 - (f * kRowInnerPadFrac) - lay.value_col_w - (f * kSliderGapFrac);
    float tw = lay.list.W() * sm.slider_frac;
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
    const float header_off = has_sub_header ? (lay.font * MetricsFor(gs).header_h) : 0.0F;
    const Rect area{lay.list.x0, lay.list.y0 + header_off, lay.list.x1, lay.list.y1};
    lay.row_area = area;
    // Normalize to the top of a row after resizing or changing the menu model.
    float top = 0.0F;
    for (const Row& row : rows)
    {
        const float h = RowHeight(row, lay.font, gs);
        if (top + h > scroll + kRowBoundaryEpsilon)
        {
            break;
        }
        top += h;
    }
    float y = area.y0 - top;
    lay.content_h = header_off;
    MeasureValueColumns(c, rows, lay, ui_theme);
    for (std::size_t i = 0U; i < rows.size(); ++i)
    {
        const float h = RowHeight(rows[i], lay.font, gs);
        lay.content_h += h;
        const Rect full{area.x0, y, area.x1, y + h};
        y += h;
        if (full.y0 >= area.y0 - kRowBoundaryEpsilon && full.y1 <= area.y1 + kRowBoundaryEpsilon)
        {
            lay.rows.push_back(BuildRowBox(c, lay, rows[i], static_cast<int>(i), full, ui_theme));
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
        return cy - (MeasureUiText(canvas, s, sz > 0.0F ? sz : font, theme).y * kHalf);
    }
};

void DrawSingleTab(const DrawCtx& ctx, const Rect& r, const std::string& name, int idx, bool active,
                   bool tab_focused)
{
    constexpr float kIconHalfPx = 4.0F;
    constexpr float kTabPadPx = 4.0F;
    constexpr float kIconInsetPx = 6.0F;
    constexpr float kIconStepPx = 11.0F;
    const bool gs = ctx.theme.HasGameStyle();
    const int px = GamePixelScale(ctx.canvas);
    const auto sf = static_cast<float>(px);
    if (gs || active)
    {
        DrawUiBox(ctx.canvas, r, ctx.theme, ctx.alpha, ctx.radius, active && tab_focused);
    }
    const float cy = (r.y0 + r.y1) * kHalf;
    float tx = r.x0 + (ctx.font * kTabTextOffsetXFrac);
    if (gs)
    {
        const float icon_x = r.x0 + (sf * kIconInsetPx);
        DrawGameIcon8(ctx.canvas, {icon_x, cy - (kIconHalfPx * sf)},
                      kTabIconIds[static_cast<std::size_t>(idx) % kMaxMenuTabs], px, ctx.theme,
                      ctx.alpha);
        tx = icon_x + (kIconStepPx * sf);
        if (active && tab_focused)
        {
            DrawCursorSprite(ctx.canvas, {r.x0 + (sf * kTabPadPx), cy}, ctx.font, ctx.theme,
                             ctx.alpha);
        }
    }
    const float max_w = std::max(1.0F, r.x1 - tx - (gs ? sf * kTabPadPx : 0.0F));
    const std::string fit = FitUiText(ctx.canvas, name, ctx.font, max_w, ctx.theme, true);
    const Vec2 t = MeasureUiText(ctx.canvas, fit, ctx.font, ctx.theme, true);
    const Color4 inactive_col = gs ? ctx.theme.text_primary : ctx.theme.text_secondary;
    const Color4 active_col = gs ? ctx.theme.accent : ctx.theme.text_primary;
    DrawUiText(ctx.canvas, {tx, r.y0 + ((r.H() - t.y) * kHalf)}, ctx.font,
               active ? active_col : inactive_col, ctx.alpha, fit, ctx.theme, true, gs && active);
    ctx.canvas.Note(ProbeKind::Label, "tab", {tx, r.y0, tx + t.x, r.y1});
}

void DrawTabs(const DrawCtx& ctx, const Layout& lay, const Model& model, const MenuState& st,
              std::string_view title)
{
    const bool gs = ctx.theme.HasGameStyle();
    const auto sf = static_cast<float>(GamePixelScale(ctx.canvas));
    if (gs)
    {
        DrawGameWindow(ctx.canvas, lay.rail, ctx.theme, ctx.alpha, 0);
    }
    const float tx = lay.rail.x0 + (gs ? (sf * 10.0F) : (ctx.font * kTitleOffsetXFrac));
    const float ty = lay.rail.y0 + (gs ? (sf * 10.0F) : (ctx.font * kTitleOffsetYFrac));
    const float tw = std::max(1.0F, lay.rail.W() - (gs ? (sf * 20.0F) : 0.0F));
    DrawUiText(ctx.canvas, {tx, ty}, ctx.font, ctx.theme.accent, ctx.alpha,
               FitUiText(ctx.canvas, title, ctx.font, tw, ctx.theme, true), ctx.theme, true);
    if (!gs && model.vanilla)
    {
        const float bf = ctx.font * kBadgeFontScale;
        const float bw = MeasurePillBadge(ctx.canvas, "Vanilla", bf);
        DrawPillBadge(ctx.canvas, {lay.rail.x1 - bw, ty}, "Vanilla", bf, ctx.theme.card_active,
                      ctx.theme.accent, ctx.alpha);
    }
    const int count = std::min(model.tab_count, static_cast<int>(kMaxMenuTabs));
    const bool tab_focused = st.in_tabs && st.sub_view == SubViewKind::None;
    for (int i = 0; i < count; ++i)
    {
        DrawSingleTab(ctx, lay.tabs[static_cast<std::size_t>(i)],
                      model[static_cast<std::size_t>(i)].name, i, i == st.tab, tab_focused);
    }
}

void DrawValueRow(const DrawCtx& ctx, const RowBox& b, const Row& r, float cy, bool focused)
{
    const bool gs = ctx.theme.HasGameStyle();
    const int v = r.get ? r.get() : r.min;
    const float mid = (b.arrow_l.x1 + b.arrow_r.x0) * kHalf;
    const std::string vt =
        FitUiText(ctx.canvas, r.ValueText(v), ctx.font, b.arrow_r.x0 - b.arrow_l.x1, ctx.theme);
    const float tw = MeasureUiText(ctx.canvas, vt, ctx.font, ctx.theme, true).x;
    DrawUiText(ctx.canvas, {mid - (tw * kHalf), ctx.CenterTextY(cy, vt)}, ctx.font,
               (gs && focused) ? ctx.theme.accent : ctx.theme.text_primary, ctx.alpha, vt,
               ctx.theme, true, gs && focused);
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

void DrawExpanderIndicator(const DrawCtx& ctx, const RowBox& b, const Row& r, float cy,
                           bool focused)
{
    constexpr std::size_t kSymDown = 1U;
    constexpr std::size_t kSymRight = 5U;
    constexpr float kExpPadPx = 2.0F;
    const bool gs = ctx.theme.HasGameStyle();
    const std::size_t sym = r.expanded ? kSymDown : kSymRight;
    if (gs && sym < ctx.theme.font_symbols.size() && ctx.theme.font_symbols[sym].Valid())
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
    const char* glyph = r.expanded ? "v" : ">";
    const Vec2 gt = MeasureUiText(ctx.canvas, glyph, ctx.font, ctx.theme, true);
    DrawUiText(ctx.canvas, {b.value.x1 - gt.x, ctx.CenterTextY(cy, glyph)}, ctx.font,
               ctx.theme.accent, ctx.alpha, glyph, ctx.theme, true, gs && focused);
}

void DrawNonValueDetail(const DrawCtx& ctx, const RowBox& b, const Row& r, float cy, bool focused)
{
    if (r.kind == Row::Kind::Expander)
    {
        DrawExpanderIndicator(ctx, b, r, cy, focused);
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
        DrawUiText(ctx.canvas, {dx, ctx.CenterTextY(cy, d)}, ctx.font, col, ctx.alpha, d, ctx.theme,
                   false, lift);
        ctx.canvas.Note(ProbeKind::Value, r.label, b.value);
    }
    if (r.kind == Row::Kind::SubView)
    {
        DrawChevron(ctx.canvas, {b.value.x1 - (ctx.font * kArrowW), b.row.y0, b.value.x1, b.row.y1},
                    1.0F, false, ctx.font, ctx.theme, ctx.alpha);
    }
}

void DrawHeaderRow(const DrawCtx& ctx, const RowBox& b, const Row& r, float cy)
{
    const float tx = b.row.x0 + (ctx.font * kRowInnerPadFrac);
    const float hf = ctx.font * MetricsFor(ctx.theme.HasGameStyle()).header_font_scale;
    DrawUiText(ctx.canvas, {tx, ctx.CenterTextY(cy, r.label, hf)}, hf, ctx.theme.accent, ctx.alpha,
               r.label, ctx.theme, true);
    ctx.canvas.Note(
        ProbeKind::Label, "header",
        {tx, b.row.y0, tx + MeasureUiText(ctx.canvas, r.label, hf, ctx.theme, true).x, b.row.y1});
    ctx.canvas.Line({b.row.x0, b.row.y1 - 1.0F}, {b.row.x1, b.row.y1 - 1.0F},
                    ctx.Col(ctx.theme.border));
}

void DrawRowBackground(const DrawCtx& ctx, const RowBox& b, const Row& r, float sf, bool focused)
{
    if (!ctx.theme.HasGameStyle())
    {
        DrawFocusFrame(ctx.canvas, b.row, ctx.theme, ctx.alpha, ctx.radius, focused);
        return;
    }
    constexpr float kDivPadPx = 4.0F;
    constexpr float kDivInsetPx = 2.0F;
    DrawGameSubBox(ctx.canvas, b.row.Inset(sf * kHalf), ctx.theme, ctx.alpha, focused, false);
    const bool has_right = r.kind != Row::Kind::Action || (r.detail && !r.detail().empty());
    const float div_x = (b.track.Empty() ? b.value.x0 : b.track.x0) - (sf * kDivPadPx);
    if (has_right && div_x > b.label.x1 + (sf * kDivInsetPx))
    {
        ctx.canvas.Line({div_x, b.row.y0 + (sf * kDivInsetPx)},
                        {div_x, b.row.y1 - (sf * kDivInsetPx)}, ctx.Col(ctx.theme.border), sf);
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
    const bool gs = ctx.theme.HasGameStyle();
    const bool lift = gs && focused;
    const auto sf = static_cast<float>(GamePixelScale(ctx.canvas));
    DrawRowBackground(ctx, b, r, sf, focused);
    if (focused)
    {
        DrawCursorSprite(ctx.canvas, {b.label.x0 - (gs ? kDouble * sf : 0.0F), cy}, ctx.font,
                         ctx.theme, ctx.alpha);
    }
    const std::string label = FitUiText(ctx.canvas, r.label, ctx.font, b.label.W(), ctx.theme);
    DrawUiText(ctx.canvas, {b.label.x0, ctx.CenterTextY(cy, label)}, ctx.font,
               lift ? ctx.theme.accent : ctx.theme.text_primary, ctx.alpha, label, ctx.theme, false,
               lift);
    ctx.canvas.Note(ProbeKind::Label, r.label, b.label);
    if (!r.badge.empty())
    {
        constexpr float kBadgePadYFrac = 0.18F;
        const float bf = ctx.font * kBadgeFontScale;
        const float bx = b.label.x0 + MeasureUiText(ctx.canvas, label, ctx.font, ctx.theme).x +
                         (ctx.font * kHalf);
        const float by =
            cy - (ctx.canvas.Measure(r.badge, bf, true).y * kHalf) - (bf * kBadgePadYFrac);
        DrawPillBadge(ctx.canvas, {bx, by}, r.badge, bf, ctx.theme.card_active, ctx.theme.accent,
                      ctx.alpha);
    }
    if (r.kind == Row::Kind::Value)
    {
        DrawValueRow(ctx, b, r, cy, focused);
    }
    else
    {
        DrawNonValueDetail(ctx, b, r, cy, focused);
    }
}

void DrawRows(const DrawCtx& ctx, const Layout& lay, const Model& model, const MenuState& st)
{
    const std::span<const Row> rows = ActiveRows(model, st);
    const bool is_sub = st.sub_view != SubViewKind::None && st.sub_view != SubViewKind::SaveStates;
    const bool gs = ctx.theme.HasGameStyle();
    if (is_sub && !model.sub_title.empty())
    {
        const float hdr_f = ctx.font * MetricsFor(gs).header_font_scale;
        DrawUiText(ctx.canvas, {lay.list.x0 + (ctx.font * kRowInnerPadFrac), lay.list.y0}, hdr_f,
                   ctx.theme.accent, ctx.alpha, model.sub_title, ctx.theme, true);
    }
    ctx.canvas.PushClipRect(lay.row_area, true);
    const int focused_index = ActiveFocusIndex(st);
    for (const RowBox& b : lay.rows)
    {
        DrawSingleRow(ctx, b, rows[static_cast<std::size_t>(b.index)],
                      (!st.in_tabs || is_sub) && b.index == focused_index);
    }
    ctx.canvas.PopClipRect();
    if (gs && !lay.scrollbar.Empty())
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
    return s.occupied ? s.timestamp : std::string("Empty");
}

void DrawSaveCard(const DrawCtx& ctx, const Rect& card, const SaveGridSlot& s, bool focused)
{
    constexpr float kSaveCursorGapPx = 2.0F;
    constexpr float kSaveTextIndentPx = 24.0F;
    constexpr float kSaveCardPadPx = 4.0F;
    const float f = ctx.font;
    const bool gs = ctx.theme.HasGameStyle();
    const bool lift = gs && focused;
    const auto sf = static_cast<float>(GamePixelScale(ctx.canvas));
    const float pad = gs ? (sf * kSaveCardPadPx) : (f * kHalf);
    const Rect thumb{card.x0 + pad, card.y0 + pad, card.x1 - pad,
                     card.y0 + (card.H() * MetricsFor(gs).save_thumb_ratio)};
    DrawUiBox(ctx.canvas, card, ctx.theme, ctx.alpha, ctx.radius, focused);
    if (s.thumbnail != kInvalidTexture && s.occupied)
    {
        ctx.canvas.Image(s.thumbnail, thumb);
    }
    else
    {
        ctx.canvas.Fill(thumb, ctx.Col(ctx.theme.rail), gs ? 0.0F : (ctx.radius * kHalf));
    }
    const std::string title = "Slot " + std::to_string(s.slot);
    const float title_f = f * MetricsFor(gs).help_font_scale;
    const float sub_f =
        gs ? (static_cast<float>(std::max(1, GamePixelScale(ctx.canvas) - 1)) * kGameGlyphBaseH)
           : (f * kBadgeFontScale);
    const float ty = thumb.y1 + (pad * kHalf);
    const float text_x = card.x0 + pad + (gs ? (kSaveTextIndentPx * sf) : 0.0F);
    const float title_h = MeasureUiText(ctx.canvas, title, title_f, ctx.theme, true).y;
    DrawUiText(ctx.canvas, {text_x, ty}, title_f, lift ? ctx.theme.accent : ctx.theme.text_primary,
               ctx.alpha, title, ctx.theme, true, lift);
    const std::string fit_sub = FitUiText(ctx.canvas, SaveSlotSubLabel(s), sub_f,
                                          std::max(1.0F, card.x1 - text_x - pad), ctx.theme);
    DrawUiText(ctx.canvas, {text_x, ty + title_h}, sub_f,
               s.occupied ? ctx.theme.text_secondary : ctx.theme.text_muted, ctx.alpha, fit_sub,
               ctx.theme);
    if (lift)
    {
        DrawCursorSprite(ctx.canvas, {text_x - (kSaveCursorGapPx * sf), ty + (title_h * kHalf)}, f,
                         ctx.theme, ctx.alpha);
    }
    ctx.canvas.Note(ProbeKind::Label, title, card);
}

void DrawSaveGrid(const DrawCtx& ctx, const Layout& lay, const Model& model, const MenuState& st)
{
    const bool gs = ctx.theme.HasGameStyle();
    for (std::size_t i = 0U; i < kSaveActionCount; ++i)
    {
        const Rect& br = lay.save_action_btns[i];
        const bool sel = std::cmp_equal(i, st.save_action);
        DrawUiBox(ctx.canvas, br, ctx.theme, ctx.alpha, ctx.radius, sel);
        const Vec2 ts = MeasureUiText(ctx.canvas, kSaveActionNames[i], ctx.font, ctx.theme, true);
        DrawUiText(ctx.canvas,
                   {br.x0 + ((br.W() - ts.x) * kHalf), br.y0 + ((br.H() - ts.y) * kHalf)}, ctx.font,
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
    const std::span<const Row> rows = ActiveRows(model, st);
    const int focus = ActiveFocusIndex(st);
    if (focus < 0 || !std::cmp_less(focus, rows.size()))
    {
        return {};
    }
    const Row& row = rows[static_cast<std::size_t>(focus)];
    if (row.slider)
    {
        return st.editing_slider ? "Adjust with Left/Right; Select or Back to finish."
                                 : "Select to adjust. " + row.help;
    }
    return row.help;
}

void DrawHelpBar(const DrawCtx& ctx, const Layout& lay, const Model& model, const MenuState& st)
{
    constexpr float kGameHelpPadPx = 8.0F;
    const bool gs = ctx.theme.HasGameStyle();
    const float hf = ctx.font * MetricsFor(gs).help_font_scale;
    const float pad_x =
        gs ? (static_cast<float>(GamePixelScale(ctx.canvas)) * kGameHelpPadPx) : 0.0F;
    if (gs)
    {
        DrawGameSubBox(ctx.canvas, lay.help_bar, ctx.theme, ctx.alpha, false, true);
    }
    else
    {
        ctx.canvas.Line({lay.help_bar.x0, lay.help_bar.y0}, {lay.help_bar.x1, lay.help_bar.y0},
                        ctx.Col(ctx.theme.border));
    }
    const std::string fit =
        FitUiText(ctx.canvas, FocusedHelpText(model, st), hf,
                  std::max(1.0F, lay.help_bar.W() - (pad_x * kDouble)), ctx.theme);
    const float ty = lay.help_bar.y0 +
                     ((lay.help_bar.H() - MeasureUiText(ctx.canvas, fit, hf, ctx.theme).y) * kHalf);
    DrawUiText(ctx.canvas, {lay.help_bar.x0 + pad_x, ty}, hf,
               gs ? ctx.theme.text_primary : ctx.theme.text_secondary, ctx.alpha, fit, ctx.theme);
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
        DrawUiText(ctx.canvas, {lay.dialog.x0 + f, y}, f, ctx.theme.text_primary, ctx.alpha, line,
                   ctx.theme);
        y += f * kDialogLineHeightFrac;
    }
    static constexpr std::array<const char*, 2> kButtons = {"Cancel", "Confirm"};
    for (int i = 0; i < 2; ++i)
    {
        const Rect& r = lay.dialog_btn[static_cast<std::size_t>(i)];
        const bool sel = st.dialog_btn == i;
        DrawUiBox(ctx.canvas, r, ctx.theme, ctx.alpha, ctx.radius, sel);
        if (gs && sel)
        {
            DrawCursorSprite(ctx.canvas, {r.x0 + (f * kDialogCursorFrac), (r.y0 + r.y1) * kHalf}, f,
                             ctx.theme, ctx.alpha);
        }
        const Vec2 t =
            MeasureUiText(ctx.canvas, kButtons[static_cast<std::size_t>(i)], f, ctx.theme, true);
        DrawUiText(ctx.canvas, {r.x0 + ((r.W() - t.x) * kHalf), r.y0 + ((r.H() - t.y) * kHalf)}, f,
                   i == 1 ? ctx.theme.danger : ctx.theme.text_primary, ctx.alpha,
                   kButtons[static_cast<std::size_t>(i)], ctx.theme, true, gs && sel);
    }
}

Rect ResolveFocusedRect(const Layout& lay, const MenuState& st) noexcept
{
    if (st.dialog)
    {
        return lay.dialog_btn[static_cast<std::size_t>(core::Clamp(st.dialog_btn, 0, 1))];
    }
    if (st.sub_view == SubViewKind::SaveStates)
    {
        return lay.save_cards[static_cast<std::size_t>(
            core::Clamp(st.sub_focus, 0, static_cast<int>(kSaveGridSlots) - 1))];
    }
    if (st.in_tabs && st.sub_view == SubViewKind::None)
    {
        return lay.tabs[static_cast<std::size_t>(
            core::Clamp(st.tab, 0, static_cast<int>(kMaxMenuTabs) - 1))];
    }
    const int target = ActiveFocusIndex(st);
    for (const RowBox& b : lay.rows)
    {
        if (b.index == target)
        {
            return b.row;
        }
    }
    return {};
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
        const float pad = static_cast<float>(GamePixelScale(ctx.canvas)) * kFooterPadPx;
        footer_inner = {lay.footer.x0 + pad, lay.footer.y0, lay.footer.x1 - pad, lay.footer.y1};
    }
    DrawHints(ctx.canvas, footer_inner, lay.font * MetricsFor(gs).footer_font_scale, hints,
              bindings, device, true, &ctx.theme);
    ctx.canvas.Note(ProbeKind::Region, "menu-footer", lay.footer);
}

}

std::string Row::ValueText(int v) const
{
    if (!options.empty())
    {
        return options[static_cast<std::size_t>(
            core::Clamp(v - min, 0, static_cast<int>(options.size()) - 1))];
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
        LayoutSaveGrid(lay);
    }
    else
    {
        const bool has_sub_hdr = st.sub_view != SubViewKind::None && !model.sub_title.empty();
        LayoutRows(c, ActiveRows(model, st), ActiveMenuScroll(model, st), lay, has_sub_hdr,
                   ui_theme);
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
    if (const Result nav = Navigate(model, st, fired, sfx_out); nav != Result::None)
    {
        res = nav;
    }
    ClampFocus(st, model);
    // Recompute after tab/subview navigation. Keep the focused row fully visible.
    if (st.sub_view != SubViewKind::SaveStates)
    {
        KeepFocusVisible(ComputeLayout(c, model, st, ui_theme), model, st, ui_theme.HasGameStyle());
    }
    return res;
}

void Draw(const Canvas& c, const Model& model, const MenuState& st, Device device,
          const Keybindings& bindings, float alpha, std::string_view title,
          const theme::UiTheme& ui_theme)
{
    constexpr float kGameOpenCutoff = 0.85F;
    const Layout lay = ComputeLayout(c, model, st, ui_theme);
    const DrawCtx ctx{c, ui_theme, lay.font, lay.font * kRadiusFrac, alpha};
    const bool gs = ui_theme.HasGameStyle();
    c.Fill(c.Frame().Window(), ctx.Col(Color4(0.0F, 0.0F, 0.0F, MetricsFor(gs).scrim_alpha)));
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
