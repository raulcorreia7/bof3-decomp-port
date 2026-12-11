#pragma once

#include "engine/ui/canvas.h"
#include "engine/ui/prompts.h"
#include "engine/ui/theme.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

struct SDL_GPUTexture;

namespace engine::ui
{

enum class SubViewKind : std::uint8_t
{
    None = 0,
    SaveStates = 1,
    Boosters = 2,
    GamepadBindings = 3,
    KeyboardBindings = 4,
    MemoryCards = 5,
    RadialSlots = 6,
    GameplaySettings,
    RecoverySettings,
    SessionActions,
    DisplayFilters,
    TextureSettings,
    DisplayColor,
    DisplayHud,
    SoundOutput,
    SoundBehavior,
    StickSettings,
    SearchSettings,
};

struct Row
{
    enum class Kind : std::uint8_t
    {
        Value,
        Action,
        Expander,
        SubView,
        Header,
    };

    Kind kind = Kind::Action;
    std::string label;
    std::string help;
    std::string badge;
    int min = 0;
    int max = 1;
    int step = 1;
    bool slider = false;
    bool expanded = false;
    std::function<int()> get;
    std::function<void(int)> set;
    std::vector<std::string> options;
    std::function<std::string(int)> fmt;
    std::function<std::string()> detail;
    std::function<void()> run;
    std::string confirm;

    [[nodiscard]] bool Focusable() const { return kind != Kind::Header; }

    [[nodiscard]] std::string ValueText(int v) const;
};

inline constexpr std::size_t kDefaultMenuTabs = 4U;
inline constexpr std::size_t kMaxMenuTabs = 5U;
inline constexpr std::size_t kSaveGridCols = 5U;
inline constexpr std::size_t kSaveGridRows = 2U;
inline constexpr std::size_t kSaveGridSlots = kSaveGridCols * kSaveGridRows;

struct SaveGridSlot
{
    int slot = 1;
    bool occupied = false;
    bool corrupted = false;
    std::string timestamp;
    SDL_GPUTexture* thumbnail = nullptr;
};

struct Tab
{
    std::string name;
    std::string help;
    std::vector<Row> rows;
};

struct Model
{
    std::array<Tab, kMaxMenuTabs> tabs{};
    int tab_count = static_cast<int>(kDefaultMenuTabs);
    bool vanilla = false;
    std::string sub_title;
    std::vector<Row> sub_rows;
    std::array<SaveGridSlot, kSaveGridSlots> save_grid{};
    std::function<void(int slot, int action)> save_grid_run;

    [[nodiscard]] Tab& operator[](std::size_t idx) { return tabs[idx]; }

    [[nodiscard]] const Tab& operator[](std::size_t idx) const { return tabs[idx]; }
};

struct MenuState
{
    int tab = 0;
    bool in_tabs = false;
    bool editing_slider = false;
    bool search_typing = false;
    std::string search_query;
    std::array<int, kMaxMenuTabs> focus{};
    std::array<float, kMaxMenuTabs> scroll{};
    std::array<bool, kMaxMenuTabs> advanced_open{};
    SubViewKind sub_view = SubViewKind::None;
    int sub_focus = 0;
    float sub_scroll = 0.0F;
    int save_action = 0; // 0=Load, 1=Save, 2=Delete
    bool dialog = false;
    int dialog_btn = 0;
    std::string dialog_text;
    std::function<void()> dialog_run;
    Vec2 last_mouse{-1.0F, -1.0F};

    void ResetTransientOnClose()
    {
        in_tabs = false;
        editing_slider = false;
        search_typing = false;
        search_query.clear();
        advanced_open.fill(false);
        sub_view = SubViewKind::None;
        sub_focus = 0;
        sub_scroll = 0.0F;
        save_action = 0;
        dialog = false;
        dialog_run = {};
    }
};

struct Mouse
{
    Vec2 pos{-1.0F, -1.0F};
    bool clicked = false;
    bool right_clicked = false;
    float wheel = 0.0F;
};

struct RowBox
{
    int index = 0;
    Rect row;
    Rect label;
    Rect value;
    Rect arrow_l;
    Rect arrow_r;
    Rect track;
};

struct Layout
{
    Rect panel;
    Rect rail;
    Rect list;
    Rect list_frame;
    Rect row_area;
    Rect scrollbar;
    Rect help_bar;
    Rect footer;
    std::array<Rect, kMaxMenuTabs> tabs{};
    std::vector<RowBox> rows;
    std::array<Rect, kSaveGridSlots> save_cards{};
    std::array<Rect, 3> save_action_btns{};
    Rect focused_rect{};
    float font = 16.0F;
    float content_h = 0.0F;
    float value_col_w = 0.0F;
    float slider_track_w = 0.0F;
    Rect dialog;
    std::array<Rect, 2> dialog_btn{};
    std::vector<std::string> dialog_lines;
};

enum class Result : std::uint8_t
{
    None,
    Changed,
    Close,
};

[[nodiscard]] Layout ComputeLayout(const Canvas& c, const Model& model, const MenuState& st,
                                   const theme::UiTheme& ui_theme = theme::MakeNeutralTheme());
Result Update(const Canvas& c, Model& model, MenuState& st, NavMask fired, const Mouse& mouse,
              const theme::UiTheme& ui_theme = theme::MakeNeutralTheme(),
              machine::SkinSfxId* sfx_out = nullptr);
void Draw(const Canvas& c, const Model& model, const MenuState& st, Device device,
          const Keybindings& bindings, float alpha, std::string_view title,
          const theme::UiTheme& ui_theme = theme::MakeNeutralTheme());

[[nodiscard]] Row Toggle(std::string label, bool& value, std::string help = {});
[[nodiscard]] Row Choice(std::string label, std::vector<std::string> options,
                         std::function<int()> get, std::function<void(int)> set,
                         std::string help = {}, std::string badge = {});
[[nodiscard]] Row Slider(std::string label, int min, int max, int step, std::string unit,
                         std::function<int()> get, std::function<void(int)> set,
                         std::string help = {}, std::string badge = {});
[[nodiscard]] Row Action(std::string label, std::function<void()> run,
                         std::function<std::string()> detail = {}, std::string confirm = {},
                         std::string help = {}, std::string badge = {});
[[nodiscard]] Row Expander(std::string label, bool expanded, std::function<void()> toggle,
                           std::string help = {});
[[nodiscard]] Row SubViewRow(std::string label, std::function<void()> open,
                             std::function<std::string()> detail = {}, std::string help = {});
[[nodiscard]] Row Header(std::string label);

} // namespace engine::ui
