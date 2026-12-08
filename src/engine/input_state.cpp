#include "input_state.h"

#include "psx/backend.h"

#include "core/log.h"
#include "core/strings.h"
#include "engine/disk_worker.h"
#include "engine/keybindings.h"
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_init.h>
#include <SDL3/SDL_joystick.h>
#include <SDL3/SDL_keyboard.h>
#include <SDL3/SDL_scancode.h>
#include <SDL3/SDL_stdinc.h>
#include <SDL3/SDL_timer.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace engine
{
namespace
{
constexpr std::size_t kMaxGamepads = 4U;
constexpr float kAxisMax = 32767.0F;
constexpr float kNsPerUs = 1000.0F;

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
    bool active = false;
    Keybindings current_bindings = DefaultKeybindings();
    std::array<std::vector<KeyChord>, kInputActionCount> key_chords{};
    std::array<ConnectedPad, kMaxGamepads> pads{};
    std::size_t pad_count = 0U;
    float last_pad_poll_us = 0.0F;
    InputRouter router;
    psx::OverlaySdlEventFn prev_event_cb = nullptr;
};

InputState s_input;

SDL_Scancode ResolveKeyName(std::string_view name)
{
    const std::string lower = core::LowerAscii(core::TrimAscii(name));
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
    const std::string owned(core::TrimAscii(name));
    return SDL_GetScancodeFromName(owned.c_str());
}

void CompileBindings(const Keybindings& bindings)
{
    s_input.current_bindings = bindings;
    CompileChords(
        bindings.keys, SDL_SCANCODE_UNKNOWN, ResolveKeyName,
        [](const std::string& name)
        {
            core::Log::Warn(
                "input", "\"{}\" in [input.keys] is not a key name; that binding is ignored", name);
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
        core::Log::Warn("input", "cannot read \"{}\": {}; keeping the previous key bindings",
                        s_input.file.string(), error);
        return;
    }
    CompileBindings(parsed);
    if (log_reload)
    {
        core::Log::Info("input", "reloaded the input bindings from \"{}\"", s_input.file.string());
    }
}

void MaybeReloadFile()
{
    if (s_input.file.empty() || !SharedDiskWorker().ConsumeWatchedFileChanged())
    {
        return;
    }
    LoadOrReload(true);
}

void AddGamepad(SDL_JoystickID id)
{
    for (std::size_t i = 0; i < s_input.pad_count; ++i)
    {
        if (s_input.pads[i].id == id)
        {
            return;
        }
    }
    if (s_input.pad_count >= kMaxGamepads)
    {
        core::Log::Warn("input", "ignoring gamepad {}: max {} pads connected",
                        static_cast<unsigned>(id), kMaxGamepads);
        return;
    }
    SDL_Gamepad* pad = SDL_OpenGamepad(id);
    if (pad == nullptr)
    {
        core::Log::Warn("input", "cannot open gamepad {}", static_cast<unsigned>(id));
        return;
    }
    const char* raw_name = SDL_GetGamepadName(pad);
    std::string name = raw_name != nullptr ? raw_name : "Gamepad";
    core::Log::Info("input", "gamepad connected: \"{}\"", name);
    s_input.pads[s_input.pad_count++] = ConnectedPad{.id = id, .pad = pad, .name = std::move(name)};
}

void RemoveGamepad(SDL_JoystickID id)
{
    for (std::size_t i = 0; i < s_input.pad_count; ++i)
    {
        if (s_input.pads[i].id != id)
        {
            continue;
        }
        core::Log::Info("input", "gamepad disconnected: \"{}\"", s_input.pads[i].name);
        SDL_CloseGamepad(s_input.pads[i].pad);
        for (std::size_t j = i + 1U; j < s_input.pad_count; ++j)
        {
            s_input.pads[j - 1U] = std::move(s_input.pads[j]);
        }
        s_input.pads[--s_input.pad_count] = ConnectedPad{};
        return;
    }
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

bool ScancodeDown(SDL_Scancode code, const bool* state, int key_count)
{
    const auto check = [state, key_count](SDL_Scancode sc)
    {
        const auto idx = static_cast<int>(sc);
        return idx >= 0 && idx < key_count && state[idx];
    };
    if (code == SDL_SCANCODE_LCTRL)
    {
        return check(SDL_SCANCODE_LCTRL) || check(SDL_SCANCODE_RCTRL);
    }
    if (code == SDL_SCANCODE_LALT)
    {
        return check(SDL_SCANCODE_LALT) || check(SDL_SCANCODE_RALT);
    }
    if (code == SDL_SCANCODE_LSHIFT)
    {
        return check(SDL_SCANCODE_LSHIFT) || check(SDL_SCANCODE_RSHIFT);
    }
    return check(code);
}

bool KeyChordPressed(const KeyChord& chord, const bool* state, int key_count)
{
    if (chord.tokens.empty())
    {
        return false;
    }
    return std::ranges::all_of(chord.tokens, [state, key_count](SDL_Scancode code)
                               { return ScancodeDown(code, state, key_count); });
}

bool KeyChordBlocked(const KeyChord& chord, const std::vector<SDL_Scancode>& hidden)
{
    return std::ranges::any_of(chord.tokens, [&hidden](SDL_Scancode code)
                               { return std::ranges::find(hidden, code) != hidden.end(); });
}

std::uint32_t ReadShellKeyboardActions(const bool* state, int key_count,
                                       std::vector<SDL_Scancode>& hidden)
{
    std::uint32_t mask = 0;
    for (std::size_t i = kPadButtonCount; i < kInputActionCount; ++i)
    {
        for (const KeyChord& chord : s_input.key_chords[i])
        {
            if (!KeyChordPressed(chord, state, key_count))
            {
                continue;
            }
            mask |= (1U << i);
            if (chord.tokens.size() >= 2U)
            {
                hidden.insert(hidden.end(), chord.tokens.begin(), chord.tokens.end());
            }
        }
    }
    return mask;
}

std::uint32_t ReadKeyboardActions()
{
    int key_count = 0;
    const bool* state = SDL_GetKeyboardState(&key_count);
    if (state == nullptr || key_count <= 0)
    {
        return 0;
    }
    std::vector<SDL_Scancode> hidden;
    std::uint32_t mask = ReadShellKeyboardActions(state, key_count, hidden);
    for (std::size_t i = 0; i < kPadButtonCount; ++i)
    {
        const bool pressed = std::ranges::any_of(
            s_input.key_chords[i],
            [state, key_count, &hidden](const KeyChord& chord)
            {
                return KeyChordPressed(chord, state, key_count) && !KeyChordBlocked(chord, hidden);
            });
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
    if ((lx * lx) + (ly * ly) > (out.left_x * out.left_x) + (out.left_y * out.left_y))
    {
        out.left_x = lx;
        out.left_y = ly;
    }
    const float rx = NormalizeAxis(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHTX));
    const float ry = NormalizeAxis(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHTY));
    if ((rx * rx) + (ry * ry) > (out.right_x * out.right_x) + (out.right_y * out.right_y))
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
    const std::uint64_t t0 = SDL_GetTicksNS();
    PadDeviceState out;
    for (std::size_t i = 0; i < s_input.pad_count; ++i)
    {
        const ConnectedPad& entry = s_input.pads[i];
        if (entry.pad != nullptr && SDL_GamepadConnected(entry.pad))
        {
            MergeGamepad(entry.pad, out);
        }
    }
    const std::uint64_t t1 = SDL_GetTicksNS();
    s_input.last_pad_poll_us = static_cast<float>(t1 - t0) / kNsPerUs;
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
            core::Log::Warn("input", "cannot start gamepad support; keyboard input stays active");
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
    s_input.prev_event_cb = psx::SetOverlaySdlEventCallback(OnSdlEvent);

    if (s_input.file.empty())
    {
        SharedDiskWorker().WatchFile({});
        return;
    }
    LoadOrReload(false);
    SharedDiskWorker().WatchFile(s_input.file);
}

void CloseInputState()
{
    SharedDiskWorker().WatchFile({});
    for (std::size_t i = 0; i < s_input.pad_count; ++i)
    {
        if (s_input.pads[i].pad != nullptr)
        {
            SDL_CloseGamepad(s_input.pads[i].pad);
        }
        s_input.pads[i] = ConnectedPad{};
    }
    s_input.pad_count = 0U;
    s_input.last_pad_poll_us = 0.0F;
    s_input.active = false;
}

void SetInputLayer(InputLayer layer)
{
    s_input.router.SetLayer(layer);
}

Keybindings CurrentKeybindings()
{
    return s_input.current_bindings;
}

void ApplyKeybindings(const Keybindings& bindings)
{
    CompileBindings(bindings);
    SharedDiskWorker().SyncWatchedFile();
}

PadDeviceState CurrentGamepadState()
{
    return s_input.active ? ReadGamepadState() : PadDeviceState{};
}

int ConnectedGamepadCount()
{
    int count = 0;
    for (std::size_t i = 0; i < s_input.pad_count; ++i)
    {
        if (s_input.pads[i].pad != nullptr && SDL_GamepadConnected(s_input.pads[i].pad))
        {
            ++count;
        }
    }
    return count;
}

float LastGamepadPollUs()
{
    return s_input.last_pad_poll_us;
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

}
