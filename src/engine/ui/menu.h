#pragma once

#include "engine/ui/canvas.h"
#include "engine/ui/prompts.h"

#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace engine::ui
{

struct Row
{
    enum class Kind : std::uint8_t
    {
        Value,
        Action,
        Header,
    };

    Kind kind = Kind::Action;
    std::string label;
    int min = 0;
    int max = 1;
    int step = 1;
    bool slider = false;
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

inline constexpr std::size_t kMenuTabCount = 4;

struct Tab
{
    std::string name;
    std::vector<Row> rows;
};

using Model = std::array<Tab, kMenuTabCount>;

struct MenuState
{
    int tab = 0;
    bool in_tabs = false;
    std::array<int, kMenuTabCount> focus{};
    std::array<float, kMenuTabCount> scroll{};
    bool dialog = false;
    int dialog_btn = 0;
    std::string dialog_text;
    std::function<void()> dialog_run;
    ImVec2 last_mouse{-1.0F, -1.0F};
};

struct Mouse
{
    ImVec2 pos{-1.0F, -1.0F};
    bool clicked = false;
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
    Rect footer;
    std::array<Rect, kMenuTabCount> tabs;
    std::vector<RowBox> rows;
    float font = 16.0F;
    float content_h = 0.0F;
    Rect dialog;
    std::array<Rect, 2> dialog_btn;
    std::vector<std::string> dialog_lines;
};

enum class Result : std::uint8_t
{
    None,
    Changed,
    Close,
};

[[nodiscard]] Layout ComputeLayout(const Canvas& c, const Model& model, const MenuState& st);
Result Update(const Canvas& c, Model& model, MenuState& st, NavMask fired, const Mouse& mouse);
void Draw(const Canvas& c, const Model& model, const MenuState& st, Device device,
          const Keybindings& bindings, float alpha, std::string_view title);

[[nodiscard]] Row Toggle(std::string label, bool& value);
[[nodiscard]] Row Choice(std::string label, std::vector<std::string> options,
                         std::function<int()> get, std::function<void(int)> set);
[[nodiscard]] Row Slider(std::string label, int min, int max, int step, std::string unit,
                         std::function<int()> get, std::function<void(int)> set);
[[nodiscard]] Row Action(std::string label, std::function<void()> run,
                         std::function<std::string()> detail = {}, std::string confirm = {});
[[nodiscard]] Row Header(std::string label);

}
