#pragma once

#include "engine/keybindings.h"
#include "engine/ui/canvas.h"
#include "engine/ui/theme.h"
#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_scancode.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace engine::ui
{

enum class NavKey : std::uint8_t
{
    Up,
    Down,
    Left,
    Right,
    Confirm,
    Back,
    TabPrev,
    TabNext,
    Count,
};

constexpr std::size_t kNavKeyCount = static_cast<std::size_t>(NavKey::Count);

using NavMask = std::uint8_t;

[[nodiscard]] constexpr NavMask Bit(NavKey k)
{
    return static_cast<NavMask>(1U << static_cast<unsigned>(k));
}

struct NavBinding
{
    PadToken pad = PadToken::None;
    SDL_Scancode key = SDL_SCANCODE_UNKNOWN;
    SDL_Scancode alt = SDL_SCANCODE_UNKNOWN;
};

inline constexpr std::array<NavBinding, kNavKeyCount> kNavBindings = {{
    {PadToken::DpadUp, SDL_SCANCODE_UP, SDL_SCANCODE_UNKNOWN},
    {PadToken::DpadDown, SDL_SCANCODE_DOWN, SDL_SCANCODE_UNKNOWN},
    {PadToken::DpadLeft, SDL_SCANCODE_LEFT, SDL_SCANCODE_UNKNOWN},
    {PadToken::DpadRight, SDL_SCANCODE_RIGHT, SDL_SCANCODE_UNKNOWN},
    {PadToken::South, SDL_SCANCODE_RETURN, SDL_SCANCODE_SPACE},
    {PadToken::East, SDL_SCANCODE_ESCAPE, SDL_SCANCODE_BACKSPACE},
    {PadToken::LeftShoulder, SDL_SCANCODE_Q, SDL_SCANCODE_PAGEUP},
    {PadToken::RightShoulder, SDL_SCANCODE_E, SDL_SCANCODE_PAGEDOWN},
}};

inline constexpr NavMask kNavDirections =
    Bit(NavKey::Up) | Bit(NavKey::Down) | Bit(NavKey::Left) | Bit(NavKey::Right);

[[nodiscard]] NavMask SampleNav(const PadDeviceState& pad, const bool* keys, int key_count,
                                float deadzone);

class NavInput
{
public:
    [[nodiscard]] NavMask Update(NavMask held, float dt);
    void Rearm(NavMask held);

private:
    NavMask m_prev = 0;
    NavMask m_blocked = 0;
    std::array<float, 4> m_timer{};
    std::array<int, 4> m_repeats{};
};

enum class Device : std::uint8_t
{
    Keyboard,
    PlayStation,
    Xbox,
    Switch,
};

[[nodiscard]] SDL_GamepadType RepresentativeType(Device device);

struct Chip
{
    std::string text;
    Color32 color = 0;
    bool keycap = false;
    int ps_skin_index = -1;
    int game_ps_index = -1;
    int game_symbol_index = -1;
    std::string game_label;
};

[[nodiscard]] Chip PadChip(Device device, PadToken token);
[[nodiscard]] Chip KeyChip(std::string_view name);
[[nodiscard]] std::vector<Chip> NavChips(NavKey key, Device device);
[[nodiscard]] std::vector<Chip> BindingChips(const Keybindings& bindings, InputAction action,
                                             Device device);
[[nodiscard]] std::vector<Chip> SpecChips(std::string_view spec, Device device);

struct HintSpec
{
    const char* label = "";
    std::array<NavKey, 2> nav{NavKey::Count, NavKey::Count};
    InputAction action = InputAction::Count;
    const char* literal = nullptr;
};

inline constexpr std::array<HintSpec, 5> kMenuHints = {{
    {"Select", {NavKey::Confirm, NavKey::Count}},
    {"Back", {NavKey::Back, NavKey::Count}},
    {"Move", {NavKey::Up, NavKey::Down}},
    {"Tabs", {NavKey::TabPrev, NavKey::TabNext}},
    {"Change", {NavKey::Left, NavKey::Right}},
}};
inline constexpr std::array<HintSpec, 3> kRewindHints = {{
    {"Scrub", {NavKey::Left, NavKey::Right}},
    {"Resume here", {NavKey::Confirm, NavKey::Count}},
    {"Cancel", {NavKey::Back, NavKey::Count}},
}};
inline constexpr std::array<HintSpec, 2> kPauseHints = {{
    {"Resume", {NavKey::Count, NavKey::Count}, InputAction::Pause},
    {"Menu", {NavKey::Count, NavKey::Count}, InputAction::Menu},
}};
inline constexpr std::array<HintSpec, 3> kRadialHints = {{
    {"Release", {NavKey::Count, NavKey::Count}, InputAction::Radial},
    {"Slot", {NavKey::TabPrev, NavKey::TabNext}},
    {"Step", {NavKey::Left, NavKey::Right}},
}};
inline constexpr std::array<HintSpec, 3> kSubViewHints = {{
    {"Select", {NavKey::Confirm, NavKey::Count}},
    {"Back", {NavKey::Back, NavKey::Count}},
    {"Move", {NavKey::Up, NavKey::Down}},
}};
inline constexpr std::array<HintSpec, 4> kSaveGridHints = {{
    {"Load/Save", {NavKey::Confirm, NavKey::Count}},
    {"Back", {NavKey::Back, NavKey::Count}},
    {"Move", {NavKey::Left, NavKey::Right}},
    {"Action", {NavKey::TabPrev, NavKey::TabNext}},
}};
inline constexpr std::array<HintSpec, 4> kPickerHints = {{
    {"Move", {NavKey::Left, NavKey::Right}},
    {"Select", {NavKey::Confirm, NavKey::Count}},
    {"Folder", {NavKey::Count, NavKey::Count}, InputAction::Count, "F"},
    {"Exit", {NavKey::Back, NavKey::Count}},
}};
inline constexpr std::array<HintSpec, 2> kFatalHints = {{
    {"Close", {NavKey::Confirm, NavKey::Count}},
    {"Exit", {NavKey::Back, NavKey::Count}},
}};

[[nodiscard]] std::vector<Chip> HintChips(const HintSpec& hint, const Keybindings& bindings,
                                          Device device);

[[nodiscard]] float ChipsWidth(const Canvas& c, std::span<const Chip> chips, float size,
                               const theme::UiTheme* ui_theme = nullptr);
float DrawChips(const Canvas& c, Vec2 pos, float size, std::span<const Chip> chips,
                const theme::UiTheme* ui_theme = nullptr);

Rect DrawHints(const Canvas& c, const Rect& area, float size, std::span<const HintSpec> hints,
               const Keybindings& bindings, Device device, bool draw = true,
               const theme::UiTheme* ui_theme = nullptr);

}
