#include "engine/input_state.h"

#include "psx/host_platform.h"

#include "core/log.h"
#include "core/raii.h"
#include "core/strings.h"
#include "engine/disk_worker.h"
#include "engine/keybindings.h"
#include "engine/sdl_input.h"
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

struct SdlFreeDeleter
{
    void operator()(void* ptr) const noexcept { SDL_free(ptr); }
};

CSDLInput* s_host_listener_owner = nullptr;

const char* GamepadNameOrDefault(SDL_Gamepad* pad)
{
    const char* raw_name = pad != nullptr ? SDL_GetGamepadName(pad) : nullptr;
    return raw_name != nullptr ? raw_name : "Gamepad";
}

void ConfigureGamepadHints()
{
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "0");
#if defined(__linux__)
    SDL_SetHintWithPriority(SDL_HINT_HIDAPI_LIBUSB, "0", SDL_HINT_DEFAULT);
    SDL_SetHintWithPriority(SDL_HINT_HIDAPI_UDEV, "0", SDL_HINT_DEFAULT);
    SDL_SetHintWithPriority("SDL_JOYSTICK_DISABLE_UDEV", "1", SDL_HINT_DEFAULT);
    SDL_SetHintWithPriority(SDL_HINT_JOYSTICK_HIDAPI_8BITDO, "0", SDL_HINT_DEFAULT);
    SDL_SetHintWithPriority(SDL_HINT_JOYSTICK_HIDAPI, "0", SDL_HINT_DEFAULT);
#endif
}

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

} // namespace

CSDLInput::~CSDLInput()
{
    Close();
}

void CSDLInput::CompileBindings(const Keybindings& bindings)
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

void CSDLInput::LoadOrReload(bool log_reload)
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

void CSDLInput::MaybeReloadFile()
{
    if (m_file.empty() || !SharedDiskWorker().ConsumeWatchedFileChanged())
    {
        return;
    }
    LoadOrReload(true);
}

bool CSDLInput::HasPadId(std::uint32_t id) const noexcept
{
    for (std::size_t i = 0; i < m_pad_count; ++i)
    {
        if (m_pads[i].id == id)
        {
            return true;
        }
    }
    return false;
}

bool CSDLInput::HasPendingHotplug(std::uint32_t id, bool added) const noexcept
{
    for (std::size_t i = 0; i < m_pending_hotplug_count; ++i)
    {
        if (m_pending_hotplug[i].id == id && m_pending_hotplug[i].added == added)
        {
            return true;
        }
    }
    return false;
}

void CSDLInput::ErasePendingAt(std::size_t index) noexcept
{
    for (std::size_t j = index + 1U; j < m_pending_hotplug_count; ++j)
    {
        m_pending_hotplug[j - 1U] = m_pending_hotplug[j];
    }
    --m_pending_hotplug_count;
}

bool CSDLInput::CancelPendingAdd(std::uint32_t id) noexcept
{
    bool cancelled = false;
    for (std::size_t i = 0; i < m_pending_hotplug_count;)
    {
        if (m_pending_hotplug[i].id == id && m_pending_hotplug[i].added)
        {
            ErasePendingAt(i);
            cancelled = true;
            continue;
        }
        ++i;
    }
    return cancelled;
}

void CSDLInput::EnqueueHotplug(std::uint32_t id, bool added)
{
    if (!added)
    {
        const bool cancelled = CancelPendingAdd(id);
        if ((cancelled && !HasPadId(id)) || HasPendingHotplug(id, false))
        {
            return;
        }
    }
    else if (HasPadId(id) || HasPendingHotplug(id, true))
    {
        return;
    }
    if (m_pending_hotplug_count < m_pending_hotplug.size())
    {
        m_pending_hotplug[m_pending_hotplug_count++] = PendingHotplug{.id = id, .added = added};
    }
    else if (!added && !m_pending_hotplug.empty())
    {
        m_pending_hotplug.back() = PendingHotplug{.id = id, .added = false};
    }
}

void CSDLInput::DrainHotplug(bool one_add_limit)
{
    for (std::size_t i = 0; i < m_pending_hotplug_count;)
    {
        if (!m_pending_hotplug[i].added)
        {
            const std::uint32_t id = m_pending_hotplug[i].id;
            ErasePendingAt(i);
            RemoveGamepad(id);
            continue;
        }
        ++i;
    }
    for (std::size_t i = 0; i < m_pending_hotplug_count;)
    {
        const std::uint32_t id = m_pending_hotplug[i].id;
        ErasePendingAt(i);
        const std::size_t prev_count = m_pad_count;
        AddGamepad(id);
        if (one_add_limit && m_pad_count > prev_count)
        {
            break;
        }
    }
}

void CSDLInput::AddGamepad(std::uint32_t id)
{
    if (HasPadId(id))
    {
        return;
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
    core::Log::Info("input", "gamepad connected: \"{}\"", GamepadNameOrDefault(pad));
    m_pads[m_pad_count++] = ConnectedPad{.id = id, .pad = UniqueGamepad(pad)};
    PadDeviceState initial_state{};
    MergeGamepad(pad, initial_state);
    m_router.SuppressCurrentHeld(0U, initial_state);
    RefreshConnectedCount();
}

void CSDLInput::GamepadDeleter::operator()(SDL_Gamepad* pad) const noexcept
{
    SDL_CloseGamepad(pad);
}

void CSDLInput::RemoveGamepad(std::uint32_t id)
{
    for (std::size_t i = 0; i < m_pad_count; ++i)
    {
        if (m_pads[i].id != id)
        {
            continue;
        }
        core::Log::Info("input", "gamepad disconnected: \"{}\"",
                        GamepadNameOrDefault(m_pads[i].pad.get()));
        for (std::size_t j = i + 1U; j < m_pad_count; ++j)
        {
            m_pads[j - 1U] = std::move(m_pads[j]);
        }
        m_pads[--m_pad_count] = ConnectedPad{};
        RefreshConnectedCount();
        return;
    }
}

void CSDLInput::RefreshConnectedCount() noexcept
{
    int connected = 0;
    for (std::size_t i = 0; i < m_pad_count; ++i)
    {
        if (m_pads[i].pad && SDL_GamepadConnected(m_pads[i].pad.get()))
        {
            ++connected;
        }
    }
    m_connected_pad_count = connected;
}

void CSDLInput::HandleSdlEvent(const SDL_Event* event)
{
    if (!m_active || event == nullptr)
    {
        return;
    }
    if (event->type == SDL_EVENT_GAMEPAD_ADDED)
    {
        EnqueueHotplug(static_cast<std::uint32_t>(event->gdevice.which), true);
    }
    else if (event->type == SDL_EVENT_GAMEPAD_REMOVED)
    {
        EnqueueHotplug(static_cast<std::uint32_t>(event->gdevice.which), false);
    }
}

void CSDLInput::OnSdlEvent(const SDL_Event* event, void* userdata)
{
    if (auto* self = static_cast<CSDLInput*>(userdata))
    {
        self->HandleSdlEvent(event);
    }
}

std::uint32_t CSDLInput::ReadShellKeyboardActions(const bool* state, int key_count,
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

std::uint32_t CSDLInput::ReadKeyboardActions() const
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

PadDeviceState CSDLInput::ReadGamepadState()
{
    const std::uint64_t t0 = SDL_GetTicksNS();
    PadDeviceState out;
    int connected = 0;
    for (std::size_t i = 0; i < m_pad_count; ++i)
    {
        const ConnectedPad& entry = m_pads[i];
        if (entry.pad && SDL_GamepadConnected(entry.pad.get()))
        {
            ++connected;
            MergeGamepad(entry.pad.get(), out);
        }
    }
    m_connected_pad_count = connected;
    const std::uint64_t t1 = SDL_GetTicksNS();
    m_last_pad_poll_us = static_cast<float>(t1 - t0) / kNsPerUs;
    return out;
}

void CSDLInput::Install(std::filesystem::path file)
{
    Close();
    m_file = std::move(file);
    m_active = true;
    CompileBindings(DefaultKeybindings());

    ConfigureGamepadHints();
    if (!SDL_WasInit(SDL_INIT_GAMEPAD) && !SDL_InitSubSystem(SDL_INIT_GAMEPAD))
    {
        core::Log::Warn("input", "cannot start gamepad support; keyboard input stays active");
    }
    int count = 0;
    if (const core::UniqueHandle<SDL_JoystickID, SdlFreeDeleter> ids(SDL_GetGamepads(&count)); ids)
    {
        for (int i = 0; i < count; ++i)
        {
            AddGamepad(static_cast<std::uint32_t>(ids.get()[i]));
        }
    }
    RefreshConnectedCount();
    s_host_listener_owner = this;
    m_registered_listener = true;
    psx::SetHostEventListener(psx::HostEventPriority::Input, &CSDLInput::OnSdlEvent, this);

    if (!m_file.empty())
    {
        LoadOrReload(false);
        SharedDiskWorker().WatchFile(m_file);
        m_watching_file = true;
    }
}

void CSDLInput::Close()
{
    if (m_registered_listener)
    {
        if (s_host_listener_owner == this)
        {
            psx::SetHostEventListener(psx::HostEventPriority::Input, nullptr, nullptr);
            s_host_listener_owner = nullptr;
        }
        m_registered_listener = false;
    }
    if (m_watching_file)
    {
        SharedDiskWorker().WatchFile({});
        m_watching_file = false;
    }
    for (std::size_t i = 0; i < m_pad_count; ++i)
    {
        m_pads[i] = ConnectedPad{};
    }
    m_pad_count = 0U;
    m_connected_pad_count = 0;
    m_pending_hotplug_count = 0U;
    m_last_pad_state = PadDeviceState{};
    m_last_pad_poll_us = 0.0F;
    m_active = false;
}

void CSDLInput::SetLayer(InputLayer layer)
{
    m_router.SetLayer(layer);
}

const Keybindings& CSDLInput::CurrentBindings() const noexcept
{
    return m_current_bindings;
}

void CSDLInput::ApplyBindings(const Keybindings& bindings)
{
    CompileBindings(bindings);
    if (m_watching_file)
    {
        SharedDiskWorker().SyncWatchedFile();
    }
}

PadDeviceState CSDLInput::GamepadState() const noexcept
{
    return m_active ? m_last_pad_state : PadDeviceState{};
}

int CSDLInput::ConnectedGamepadCount() const noexcept
{
    return m_active ? m_connected_pad_count : 0;
}

PadKind CSDLInput::ActivePadKind() const noexcept
{
    if (!m_active || m_pad_count == 0U)
    {
        return PadKind::Other;
    }
    switch (SDL_GetGamepadType(m_pads[0].pad.get()))
    {
    case SDL_GAMEPAD_TYPE_PS3:
    case SDL_GAMEPAD_TYPE_PS4:
    case SDL_GAMEPAD_TYPE_PS5:
        return PadKind::PlayStation;
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO:
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_LEFT:
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT:
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR:
        return PadKind::Switch;
    case SDL_GAMEPAD_TYPE_XBOX360:
    case SDL_GAMEPAD_TYPE_XBOXONE:
        return PadKind::Xbox;
    default:
        return PadKind::Other;
    }
}

RouterOutput CSDLInput::PollRouter()
{
    if (!m_active)
    {
        return RouterOutput{};
    }
    DrainHotplug(true);
    MaybeReloadFile();
    if (!psx::IsWindowFocused())
    {
        m_last_pad_state = PadDeviceState{};
        return m_router.Update(0U, m_last_pad_state);
    }
    m_last_pad_state = ReadGamepadState();
    return m_router.Update(ReadKeyboardActions(), m_last_pad_state);
}

} // namespace engine
