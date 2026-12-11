#include "engine/input.h"

#include "core/log.h"
#include "core/strings.h"
#include "engine/input_sdl.h"
#include "engine/keybindings.h"
#include "engine/worker.h"
#include "frontend/host.h"
#include "frontend/pad_input.h"
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_keyboard.h>
#include <SDL3/SDL_scancode.h>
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
constexpr float kNsPerUs = static_cast<float>(SDL_NS_PER_US);

using KeyChord = Chord<int>;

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
    static constexpr std::array<std::pair<SDL_Scancode, SDL_Scancode>, 3> kModPairs = {{
        {SDL_SCANCODE_LCTRL, SDL_SCANCODE_RCTRL},
        {SDL_SCANCODE_LALT, SDL_SCANCODE_RALT},
        {SDL_SCANCODE_LSHIFT, SDL_SCANCODE_RSHIFT},
    }};
    for (const auto& [left, right] : kModPairs)
    {
        if (code == left)
        {
            return check(left) || check(right);
        }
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
    if (parsed == m_current_bindings)
    {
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
    DiskWorker& worker = m_worker != nullptr ? *m_worker : SharedDiskWorker();
    if (m_file.empty() || !worker.ConsumeWatchedFileChanged())
    {
        return;
    }
    LoadOrReload(true);
}

bool CSDLInput::HasPendingHotplug(std::uint32_t id, bool added) const noexcept
{
    return std::ranges::any_of(std::span(m_pending_hotplug.data(), m_pending_hotplug_count),
                               [id, added](const PendingHotplug& p)
                               { return p.id == id && p.added == added; });
}

void CSDLInput::ErasePendingAt(std::size_t index) noexcept
{
    std::move(m_pending_hotplug.begin() + static_cast<std::ptrdiff_t>(index + 1U),
              m_pending_hotplug.begin() + static_cast<std::ptrdiff_t>(m_pending_hotplug_count),
              m_pending_hotplug.begin() + static_cast<std::ptrdiff_t>(index));
    --m_pending_hotplug_count;
}

bool CSDLInput::CancelPendingAdd(std::uint32_t id) noexcept
{
    PendingHotplug* const end =
        m_pending_hotplug.data() + static_cast<std::ptrdiff_t>(m_pending_hotplug_count);
    PendingHotplug* const kept =
        std::remove_if(m_pending_hotplug.data(), end,
                       [id](const PendingHotplug& p) { return p.id == id && p.added; });
    const bool cancelled = kept != end;
    m_pending_hotplug_count = static_cast<std::size_t>(kept - m_pending_hotplug.data());
    return cancelled;
}

void CSDLInput::EnqueueHotplug(std::uint32_t id, bool added)
{
    if (!added)
    {
        const bool cancelled = CancelPendingAdd(id);
        if ((cancelled && !m_pads.HasId(id)) || HasPendingHotplug(id, false))
        {
            return;
        }
    }
    else if (m_pads.HasId(id) || HasPendingHotplug(id, true))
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
        if (m_pending_hotplug[i].added)
        {
            ++i;
            continue;
        }
        const std::uint32_t id = m_pending_hotplug[i].id;
        ErasePendingAt(i);
        RemoveGamepad(id);
    }
    while (m_pending_hotplug_count > 0U)
    {
        const std::uint32_t id = m_pending_hotplug[0].id;
        ErasePendingAt(0U);
        const std::size_t prev_count = m_pads.Size();
        AddGamepad(id);
        if (one_add_limit && m_pads.Size() > prev_count)
        {
            break;
        }
    }
}

void CSDLInput::AddGamepad(std::uint32_t id)
{
    if (SDL_Gamepad* pad = m_pads.Add(id, true))
    {
        PadDeviceState initial{};
        frontend::MergeGamepadState(pad, initial);
        m_router.SuppressCurrentHeld(0U, initial);
        m_connected_pad_count = m_pads.ConnectedCount();
    }
}

void CSDLInput::RemoveGamepad(std::uint32_t id)
{
    if (m_pads.Remove(id, true))
    {
        m_connected_pad_count = m_pads.ConnectedCount();
    }
}

void CSDLInput::OnEvent(const SDL_Event& event)
{
    if (!m_active)
    {
        return;
    }
    if (event.type == SDL_EVENT_GAMEPAD_ADDED)
    {
        EnqueueHotplug(static_cast<std::uint32_t>(event.gdevice.which), true);
    }
    else if (event.type == SDL_EVENT_GAMEPAD_REMOVED)
    {
        EnqueueHotplug(static_cast<std::uint32_t>(event.gdevice.which), false);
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
    PadDeviceState out{};
    m_connected_pad_count = m_pads.Sample(out);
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

    if (!m_pads.OpenConnected(true))
    {
        core::Log::Warn("input", "cannot start gamepad support; keyboard input stays active");
    }
    PadDeviceState initial{};
    m_connected_pad_count = m_pads.Sample(initial);
    m_router.SuppressCurrentHeld(0U, initial);
    m_registered_listener = true;
    frontend::SetHostEventListener(frontend::HostEventPriority::Input, this);

    if (!m_file.empty())
    {
        LoadOrReload(false);
        DiskWorker& worker = m_worker != nullptr ? *m_worker : SharedDiskWorker();
        worker.WatchFile(m_file);
        m_watching_file = true;
    }
}

void CSDLInput::Close()
{
    if (m_registered_listener)
    {
        frontend::RemoveHostEventListener(frontend::HostEventPriority::Input, this);
        m_registered_listener = false;
    }
    if (m_watching_file)
    {
        DiskWorker& worker = m_worker != nullptr ? *m_worker : SharedDiskWorker();
        worker.WatchFile({});
        m_watching_file = false;
    }
    m_pads.Close();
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
        DiskWorker& worker = m_worker != nullptr ? *m_worker : SharedDiskWorker();
        worker.SyncWatchedFile();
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
    return m_active ? m_pads.ActiveKind() : PadKind::Other;
}

RouterOutput CSDLInput::PollRouter()
{
    if (!m_active)
    {
        return RouterOutput{};
    }
    DrainHotplug(true);
    MaybeReloadFile();
    if (!frontend::IsWindowFocused())
    {
        m_last_pad_state = PadDeviceState{};
        return m_router.Update(0U, m_last_pad_state);
    }
    m_last_pad_state = ReadGamepadState();
    return m_router.Update(ReadKeyboardActions(), m_last_pad_state);
}

} // namespace engine
