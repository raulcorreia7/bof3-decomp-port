#include "input_state.h"

#include "psx/backend.h"
#include "psx/host_platform.h"

#include "core/log.h"
#include "core/strings.h"
#include "engine/disk_worker.h"
#include "engine/keybindings.h"
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_hints.h>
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
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace engine
{
namespace
{
constexpr float kAxisMax = 32767.0F;
constexpr float kNsPerUs = 1000.0F;

using KeyChord = Chord<int>;

InputManager* s_active_input = nullptr;

int ResolveKeyName(std::string_view name)
{
    const std::string lower = core::LowerAscii(core::TrimAscii(name));
    if (lower.empty() || lower == "none" || lower == "unbound")
    {
        return static_cast<int>(SDL_SCANCODE_UNKNOWN);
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
            return static_cast<int>(entry.code);
        }
    }
    const std::string owned(core::TrimAscii(name));
    return static_cast<int>(SDL_GetScancodeFromName(owned.c_str()));
}

bool ScancodeDown(int raw_code, const bool* state, int key_count)
{
    const auto code = static_cast<SDL_Scancode>(raw_code);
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
    return std::ranges::all_of(chord.tokens, [state, key_count](int code)
                               { return ScancodeDown(code, state, key_count); });
}

void AppendHiddenTokens(const KeyChord& chord, int* codes, std::size_t cap, std::size_t& count)
{
    for (const int token : chord.tokens)
    {
        if (count < cap)
        {
            codes[count++] = token;
        }
    }
}

bool KeyChordBlocked(const KeyChord& chord, const int* hidden, std::size_t hidden_count)
{
    const int* const end = hidden + hidden_count;
    return std::ranges::any_of(chord.tokens, [hidden, end](int code)
                               { return std::find(hidden, end, code) != end; });
}

float NormalizeAxis(Sint16 raw)
{
    return std::clamp(static_cast<float>(raw) / kAxisMax, -1.0F, 1.0F);
}

std::string_view GamepadName(SDL_Gamepad* pad)
{
    const char* name = SDL_GetGamepadName(pad);
    return name != nullptr ? name : "Gamepad";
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

} // namespace

InputManager::~InputManager()
{
    Close();
}

InputManager* InputManager::Active() noexcept
{
    return s_active_input;
}

void InputManager::CompileBindings(const Keybindings& bindings)
{
    m_current_bindings = bindings;
    CompileChords(
        bindings.keys, static_cast<int>(SDL_SCANCODE_UNKNOWN), ResolveKeyName,
        [](const std::string& name)
        {
            core::Log::Warn(
                "input", "\"{}\" in [input.keys] is not a key name; that binding is ignored", name);
        },
        m_key_chords);
    m_router.Configure(bindings);
}

void InputManager::LoadOrReload(bool log_reload)
{
    Keybindings parsed;
    std::string error;
    if (!LoadKeybindingsFile(m_file, parsed, error))
    {
        core::Log::Warn("input", "cannot read \"{}\": {}; keeping the previous key bindings",
                        m_file.string(), error);
        return;
    }
    CompileBindings(parsed);
    if (log_reload)
    {
        core::Log::Info("input", "reloaded the input bindings from \"{}\"", m_file.string());
    }
}

void InputManager::MaybeReloadFile()
{
    if (m_file.empty() || !SharedDiskWorker().ConsumeWatchedFileChanged())
    {
        return;
    }
    LoadOrReload(true);
}

void InputManager::AddGamepad(std::uint32_t id)
{
    for (std::size_t i = 0; i < m_pad_count; ++i)
    {
        if (m_pads[i].id == id)
        {
            return;
        }
    }
    if (m_pad_count >= kMaxGamepads)
    {
        core::Log::Warn("input", "ignoring gamepad {}: max {} pads connected", id, kMaxGamepads);
        return;
    }
    SDL_Gamepad* pad = SDL_OpenGamepad(static_cast<SDL_JoystickID>(id));
    if (pad == nullptr)
    {
        core::Log::Warn("input", "cannot open gamepad {}", id);
        return;
    }
    core::Log::Info("input", "gamepad connected: \"{}\"", GamepadName(pad));
    m_pads[m_pad_count++] = ConnectedPad{.id = id, .pad = pad};
    PadDeviceState initial_state{};
    MergeGamepad(pad, initial_state);
    m_router.SuppressCurrentHeld(0U, initial_state);
}

void InputManager::RemoveGamepad(std::uint32_t id)
{
    for (std::size_t i = 0; i < m_pad_count; ++i)
    {
        if (m_pads[i].id != id)
        {
            continue;
        }
        core::Log::Info("input", "gamepad disconnected: \"{}\"", GamepadName(m_pads[i].pad));
        SDL_CloseGamepad(m_pads[i].pad);
        for (std::size_t j = i + 1U; j < m_pad_count; ++j)
        {
            m_pads[j - 1U] = m_pads[j];
        }
        m_pads[--m_pad_count] = ConnectedPad{};
        return;
    }
}

void InputManager::OnSdlEvent(const SDL_Event* event, void* userdata)
{
    auto* self = static_cast<InputManager*>(userdata);
    if (self == nullptr || !self->m_active || event == nullptr)
    {
        return;
    }
    if (event->type == SDL_EVENT_GAMEPAD_ADDED)
    {
        self->AddGamepad(static_cast<std::uint32_t>(event->gdevice.which));
    }
    else if (event->type == SDL_EVENT_GAMEPAD_REMOVED)
    {
        self->RemoveGamepad(static_cast<std::uint32_t>(event->gdevice.which));
    }
}

bool MatchesShellKeyPass(const KeyChord& chord, const bool* state, int key_count, bool multi_key,
                         const int* hidden, std::size_t hidden_count)
{
    const bool is_multi = chord.tokens.size() >= 2U;
    if (is_multi != multi_key || !KeyChordPressed(chord, state, key_count))
    {
        return false;
    }
    return is_multi || !KeyChordBlocked(chord, hidden, hidden_count);
}

std::uint32_t InputManager::ReadShellKeyboardActions(const bool* state, int key_count,
                                                     HiddenKeys& hidden) const
{
    std::uint32_t mask = 0;
    for (const bool multi_key : {true, false})
    {
        for (std::size_t i = kPadButtonCount; i < kInputActionCount; ++i)
        {
            for (const KeyChord& chord : m_key_chords[i])
            {
                if (MatchesShellKeyPass(chord, state, key_count, multi_key, hidden.codes.data(),
                                        hidden.count))
                {
                    mask |= (1U << i);
                    AppendHiddenTokens(chord, hidden.codes.data(), hidden.codes.size(),
                                       hidden.count);
                }
            }
        }
    }
    return mask;
}

std::uint32_t InputManager::ReadKeyboardActions() const
{
    int key_count = 0;
    const bool* state = SDL_GetKeyboardState(&key_count);
    if (state == nullptr || key_count <= 0)
    {
        return 0;
    }
    HiddenKeys hidden{};
    std::uint32_t mask = ReadShellKeyboardActions(state, key_count, hidden);
    for (std::size_t i = 0; i < kPadButtonCount; ++i)
    {
        const bool pressed = std::ranges::any_of(
            m_key_chords[i],
            [state, key_count, &hidden](const KeyChord& chord)
            {
                return KeyChordPressed(chord, state, key_count) &&
                       !KeyChordBlocked(chord, hidden.codes.data(), hidden.count);
            });
        if (pressed)
        {
            mask |= (1U << i);
        }
    }
    return mask;
}

PadDeviceState InputManager::ReadGamepadState()
{
    const std::uint64_t t0 = SDL_GetTicksNS();
    PadDeviceState out;
    for (std::size_t i = 0; i < m_pad_count; ++i)
    {
        const ConnectedPad& entry = m_pads[i];
        if (entry.pad != nullptr && SDL_GamepadConnected(entry.pad))
        {
            MergeGamepad(entry.pad, out);
        }
    }
    const std::uint64_t t1 = SDL_GetTicksNS();
    m_last_pad_poll_us = static_cast<float>(t1 - t0) / kNsPerUs;
    return out;
}

void InputManager::Install(std::filesystem::path file)
{
    Close();
    m_file = std::move(file);
    m_active = true;
    s_active_input = this;
    CompileBindings(DefaultKeybindings());

    if (!SDL_WasInit(SDL_INIT_GAMEPAD))
    {
        SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "0");
#if defined(__linux__)
        // Avoid synchronous HIDAPI probe timeouts (~240 ms) on 8BitDo hotplug; Linux evdev opens
        // the same pad in <0.2 ms. Default priority preserves explicit user env overrides.
        SDL_SetHintWithPriority(SDL_HINT_JOYSTICK_HIDAPI_8BITDO, "0", SDL_HINT_DEFAULT);
#endif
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
            AddGamepad(static_cast<std::uint32_t>(ids[i]));
        }
        SDL_free(ids);
    }
    psx::SetHostEventListener(psx::HostEventPriority::Input, &InputManager::OnSdlEvent, this);

    if (m_file.empty())
    {
        SharedDiskWorker().WatchFile({});
        return;
    }
    LoadOrReload(false);
    SharedDiskWorker().WatchFile(m_file);
}

void InputManager::Close()
{
    if (s_active_input == this)
    {
        psx::SetHostEventListener(psx::HostEventPriority::Input, nullptr, nullptr);
        SharedDiskWorker().WatchFile({});
        s_active_input = nullptr;
    }
    for (std::size_t i = 0; i < m_pad_count; ++i)
    {
        if (m_pads[i].pad != nullptr)
        {
            SDL_CloseGamepad(m_pads[i].pad);
        }
        m_pads[i] = ConnectedPad{};
    }
    m_pad_count = 0U;
    m_last_pad_state = PadDeviceState{};
    m_last_pad_poll_us = 0.0F;
    m_active = false;
}

void InputManager::SetLayer(InputLayer layer)
{
    m_router.SetLayer(layer);
}

const Keybindings& InputManager::CurrentBindings() const noexcept
{
    return m_current_bindings;
}

void InputManager::ApplyBindings(const Keybindings& bindings)
{
    CompileBindings(bindings);
    SharedDiskWorker().SyncWatchedFile();
}

PadDeviceState InputManager::GamepadState()
{
    return m_active ? m_last_pad_state : PadDeviceState{};
}

int InputManager::ConnectedGamepadCount() const
{
    int count = 0;
    for (std::size_t i = 0; i < m_pad_count; ++i)
    {
        if (m_pads[i].pad != nullptr && SDL_GamepadConnected(m_pads[i].pad))
        {
            ++count;
        }
    }
    return count;
}

std::size_t InputManager::CopyGamepadHandles(std::span<SDL_Gamepad*> out) const noexcept
{
    std::size_t written = 0U;
    for (std::size_t i = 0; i < m_pad_count && written < out.size(); ++i)
    {
        if (m_pads[i].pad != nullptr && SDL_GamepadConnected(m_pads[i].pad))
        {
            out[written++] = m_pads[i].pad;
        }
    }
    return written;
}

RouterOutput InputManager::PollRouter()
{
    if (!m_active)
    {
        return RouterOutput{};
    }
    MaybeReloadFile();
    if (!psx::IsWindowFocused())
    {
        m_last_pad_state = PadDeviceState{};
        return m_router.Update(0U, m_last_pad_state);
    }
    m_last_pad_state = ReadGamepadState();
    return m_router.Update(ReadKeyboardActions(), m_last_pad_state);
}

void SetInputLayer(InputLayer layer)
{
    if (InputManager* input = InputManager::Active())
    {
        input->SetLayer(layer);
    }
}

Keybindings CurrentKeybindings()
{
    if (InputManager* input = InputManager::Active())
    {
        return input->CurrentBindings();
    }
    return DefaultKeybindings();
}

void ApplyKeybindings(const Keybindings& bindings)
{
    if (InputManager* input = InputManager::Active())
    {
        input->ApplyBindings(bindings);
    }
}

PadDeviceState CurrentGamepadState()
{
    if (InputManager* input = InputManager::Active())
    {
        return input->GamepadState();
    }
    return PadDeviceState{};
}

int ConnectedGamepadCount()
{
    if (InputManager* input = InputManager::Active())
    {
        return input->ConnectedGamepadCount();
    }
    return 0;
}

float LastGamepadPollUs()
{
    if (InputManager* input = InputManager::Active())
    {
        return input->LastGamepadPollUs();
    }
    return 0.0F;
}

} // namespace engine
