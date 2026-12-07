#include "input_state.h"

#include "app/keybindings.h"
#include "base/log.h"
#include "base/strings.h"
#include "psx/backend.h"

#include <SDL3/SDL_events.h>
#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_init.h>
#include <SDL3/SDL_joystick.h>
#include <SDL3/SDL_keyboard.h>
#include <SDL3/SDL_scancode.h>
#include <SDL3/SDL_stdinc.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace bof3
{
namespace
{
constexpr int kWatchIntervalFrames = 30;
constexpr float kAxisMax = 32767.0F;

using KeyChord = Chord<SDL_Scancode>;

struct ConnectedPad
{
    SDL_JoystickID id = 0;
    SDL_Gamepad* pad = nullptr;
    std::string name;
};

struct InputState
{
    std::filesystem::path file;
    std::filesystem::file_time_type last_mtime;
    bool has_mtime = false;
    bool active = false;
    int watch_countdown = 0;
    std::array<std::vector<KeyChord>, kInputActionCount> key_chords{};
    std::vector<ConnectedPad> pads;
    InputRouter router;
    OverlaySdlEventFn prev_event_cb = nullptr;
};

InputState s_input;

SDL_Scancode ResolveKeyName(std::string_view name)
{
    const std::string lower = LowerAscii(TrimAscii(name));
    if (lower.empty() || lower == "none" || lower == "unbound")
    {
        return SDL_SCANCODE_UNKNOWN;
    }

    static constexpr struct
    {
        std::string_view alias;
        SDL_Scancode code;
    } kAliases[] = {
        {"enter", SDL_SCANCODE_RETURN},   {"esc", SDL_SCANCODE_ESCAPE},
        {"spacebar", SDL_SCANCODE_SPACE}, {"shift", SDL_SCANCODE_LSHIFT},
        {"lshift", SDL_SCANCODE_LSHIFT},  {"rshift", SDL_SCANCODE_RSHIFT},
        {"ctrl", SDL_SCANCODE_LCTRL},     {"lctrl", SDL_SCANCODE_LCTRL},
        {"rctrl", SDL_SCANCODE_RCTRL},    {"alt", SDL_SCANCODE_LALT},
        {"lalt", SDL_SCANCODE_LALT},      {"ralt", SDL_SCANCODE_RALT},
        {"arrowup", SDL_SCANCODE_UP},     {"arrowdown", SDL_SCANCODE_DOWN},
        {"arrowleft", SDL_SCANCODE_LEFT}, {"arrowright", SDL_SCANCODE_RIGHT},
        {"back", SDL_SCANCODE_BACKSPACE}, {"del", SDL_SCANCODE_DELETE},
    };

    for (const auto& entry : kAliases)
    {
        if (entry.alias == lower)
        {
            return entry.code;
        }
    }
    const std::string owned(TrimAscii(name));
    return SDL_GetScancodeFromName(owned.c_str());
}

void CompileBindings(const Keybindings& bindings)
{
    CompileChords(
        bindings.keys, SDL_SCANCODE_UNKNOWN, ResolveKeyName,
        [](const std::string& name)
        {
            Log::Warn("input", "\"{}\" in [input.keys] is not a key name; that binding is ignored",
                      name);
        },
        s_input.key_chords);
    s_input.router.Configure(bindings);
}

void LoadOrReload(bool log_reload)
{
    Keybindings parsed;
    std::string error;
    if (!LoadKeybindingsFile(s_input.file, parsed, error))
    {
        Log::Warn("input", "cannot read \"{}\": {}; keeping the previous key bindings",
                  s_input.file.string(), error);
        return;
    }
    CompileBindings(parsed);
    if (log_reload)
    {
        Log::Info("input", "reloaded the input bindings from \"{}\"", s_input.file.string());
    }
}

void MaybeReloadFile()
{
    if (s_input.file.empty() || --s_input.watch_countdown > 0)
    {
        return;
    }
    s_input.watch_countdown = kWatchIntervalFrames;
    std::error_code ec;
    const auto mtime = std::filesystem::last_write_time(s_input.file, ec);
    if (ec)
    {
        return;
    }
    if (!s_input.has_mtime || mtime != s_input.last_mtime)
    {
        s_input.last_mtime = mtime;
        s_input.has_mtime = true;
        LoadOrReload(true);
    }
}

void AddGamepad(SDL_JoystickID id)
{
    const auto already = std::ranges::find_if(s_input.pads, [id](const ConnectedPad& entry)
                                              { return entry.id == id; });
    if (already != s_input.pads.end())
    {
        return;
    }
    SDL_Gamepad* pad = SDL_OpenGamepad(id);
    if (pad == nullptr)
    {
        Log::Warn("input", "cannot open gamepad {}", static_cast<unsigned>(id));
        return;
    }
    const char* raw_name = SDL_GetGamepadName(pad);
    std::string name = raw_name != nullptr ? raw_name : "Gamepad";
    Log::Info("input", "gamepad connected: \"{}\"", name);
    s_input.pads.push_back(ConnectedPad{.id = id, .pad = pad, .name = std::move(name)});
}

void RemoveGamepad(SDL_JoystickID id)
{
    const auto it = std::ranges::find_if(s_input.pads, [id](const ConnectedPad& entry)
                                         { return entry.id == id; });
    if (it == s_input.pads.end())
    {
        return;
    }
    Log::Info("input", "gamepad disconnected: \"{}\"", it->name);
    SDL_CloseGamepad(it->pad);
    s_input.pads.erase(it);
}

void OnSdlEvent(const SDL_Event* event)
{
    if (s_input.prev_event_cb != nullptr)
    {
        s_input.prev_event_cb(event);
    }
    if (!s_input.active || event == nullptr)
    {
        return;
    }
    if (event->type == SDL_EVENT_GAMEPAD_ADDED)
    {
        AddGamepad(event->gdevice.which);
    }
    else if (event->type == SDL_EVENT_GAMEPAD_REMOVED)
    {
        RemoveGamepad(event->gdevice.which);
    }
}

bool KeyChordPressed(const KeyChord& chord, const bool* state, int key_count)
{
    if (chord.tokens.empty())
    {
        return false;
    }
    return std::ranges::all_of(chord.tokens,
                               [state, key_count](SDL_Scancode code)
                               {
                                   const auto idx = static_cast<int>(code);
                                   return idx >= 0 && idx < key_count && state[idx];
                               });
}

std::uint32_t ReadKeyboardActions()
{
    int key_count = 0;
    const bool* state = SDL_GetKeyboardState(&key_count);
    if (state == nullptr || key_count <= 0)
    {
        return 0;
    }
    std::uint32_t mask = 0;
    for (std::size_t i = 0; i < kInputActionCount; ++i)
    {
        const bool pressed =
            std::ranges::any_of(s_input.key_chords[i], [state, key_count](const KeyChord& chord)
                                { return KeyChordPressed(chord, state, key_count); });
        if (pressed)
        {
            mask |= (1U << i);
        }
    }
    return mask;
}

float NormalizeAxis(Sint16 raw)
{
    return std::clamp(static_cast<float>(raw) / kAxisMax, -1.0F, 1.0F);
}

void MergeGamepad(SDL_Gamepad* pad, PadDeviceState& out)
{
    static constexpr struct
    {
        SDL_GamepadButton src = SDL_GAMEPAD_BUTTON_INVALID;
        PadToken dst = PadToken::None;
    } kButtonMap[] = {
        {SDL_GAMEPAD_BUTTON_SOUTH, PadToken::South},
        {SDL_GAMEPAD_BUTTON_EAST, PadToken::East},
        {SDL_GAMEPAD_BUTTON_WEST, PadToken::West},
        {SDL_GAMEPAD_BUTTON_NORTH, PadToken::North},
        {SDL_GAMEPAD_BUTTON_DPAD_UP, PadToken::DpadUp},
        {SDL_GAMEPAD_BUTTON_DPAD_DOWN, PadToken::DpadDown},
        {SDL_GAMEPAD_BUTTON_DPAD_LEFT, PadToken::DpadLeft},
        {SDL_GAMEPAD_BUTTON_DPAD_RIGHT, PadToken::DpadRight},
        {SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, PadToken::LeftShoulder},
        {SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, PadToken::RightShoulder},
        {SDL_GAMEPAD_BUTTON_LEFT_STICK, PadToken::LeftStick},
        {SDL_GAMEPAD_BUTTON_RIGHT_STICK, PadToken::RightStick},
        {SDL_GAMEPAD_BUTTON_START, PadToken::Start},
        {SDL_GAMEPAD_BUTTON_BACK, PadToken::Back},
        {SDL_GAMEPAD_BUTTON_GUIDE, PadToken::Guide},
    };

    for (const auto& entry : kButtonMap)
    {
        if (SDL_GetGamepadButton(pad, entry.src))
        {
            out.buttons[static_cast<std::size_t>(entry.dst)] = true;
        }
    }
    const float lx = NormalizeAxis(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTX));
    const float ly = NormalizeAxis(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTY));
    if (std::hypot(lx, ly) > std::hypot(out.left_x, out.left_y))
    {
        out.left_x = lx;
        out.left_y = ly;
    }
    const float rx = NormalizeAxis(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHTX));
    const float ry = NormalizeAxis(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHTY));
    if (std::hypot(rx, ry) > std::hypot(out.right_x, out.right_y))
    {
        out.right_x = rx;
        out.right_y = ry;
    }
    out.left_trigger = std::max(
        out.left_trigger, NormalizeAxis(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFT_TRIGGER)));
    out.right_trigger = std::max(
        out.right_trigger, NormalizeAxis(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER)));
}

PadDeviceState ReadGamepadState()
{
    PadDeviceState out;
    for (const ConnectedPad& entry : s_input.pads)
    {
        if (entry.pad != nullptr && SDL_GamepadConnected(entry.pad))
        {
            MergeGamepad(entry.pad, out);
        }
    }
    return out;
}

}

void InstallInputState(std::filesystem::path file)
{
    CloseInputState();
    s_input.file = std::move(file);
    s_input.active = true;
    CompileBindings(DefaultKeybindings());

    if (!SDL_WasInit(SDL_INIT_GAMEPAD))
    {
        if (!SDL_InitSubSystem(SDL_INIT_GAMEPAD))
        {
            Log::Warn("input", "cannot start gamepad support; keyboard input stays active");
        }
    }
    int count = 0;
    if (SDL_JoystickID* ids = SDL_GetGamepads(&count))
    {
        for (int i = 0; i < count; ++i)
        {
            AddGamepad(ids[i]);
        }
        SDL_free(ids);
    }
    s_input.prev_event_cb = SetOverlaySdlEventCallback(OnSdlEvent);

    if (s_input.file.empty())
    {
        return;
    }
    std::error_code ec;
    s_input.last_mtime = std::filesystem::last_write_time(s_input.file, ec);
    s_input.has_mtime = !ec;
    LoadOrReload(false);
    s_input.watch_countdown = kWatchIntervalFrames;
}

void CloseInputState()
{
    for (const ConnectedPad& entry : s_input.pads)
    {
        if (entry.pad != nullptr)
        {
            SDL_CloseGamepad(entry.pad);
        }
    }
    s_input.pads.clear();
    s_input.active = false;
}

void SetInputLayer(InputLayer layer)
{
    s_input.router.SetLayer(layer);
}

RouterOutput PollInputRouter()
{
    if (!s_input.active)
    {
        return RouterOutput{};
    }
    MaybeReloadFile();
    return s_input.router.Update(ReadKeyboardActions(), ReadGamepadState());
}

std::uint16_t PollInputState()
{
    return PollInputRouter().game_pad;
}

}
