#include "frontend/pad_input.h"

#include "psx/pad_bits.h"

#include "core/log.h"
#include "core/math.h"
#include "core/raii.h"
#include "frontend/host.h"
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_hints.h>
#include <SDL3/SDL_init.h>
#include <SDL3/SDL_joystick.h>
#include <SDL3/SDL_keyboard.h>
#include <SDL3/SDL_keycode.h>
#include <SDL3/SDL_scancode.h>
#include <SDL3/SDL_stdinc.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>

namespace frontend
{
namespace
{
constexpr float kAxisMax = static_cast<float>(SDL_JOYSTICK_AXIS_MAX);
constexpr float kDigitalThreshold = 0.5F;

struct SDLFreeDeleter
{
    void operator()(void* ptr) const noexcept { SDL_free(ptr); }
};

float NormAxis(Sint16 raw)
{
    return core::Clamp(static_cast<float>(raw) / kAxisMax, -1.0F, 1.0F);
}

const char* PadName(SDL_Gamepad* pad)
{
    const char* n = pad != nullptr ? SDL_GetGamepadName(pad) : nullptr;
    return n != nullptr ? n : "Gamepad";
}

struct PadBtnEntry
{
    SDL_GamepadButton sdl;
    psx::PadToken tok;
    std::uint16_t bit;
};

constexpr std::array<PadBtnEntry, 15> kGamepadTable = {{
    {SDL_GAMEPAD_BUTTON_SOUTH, psx::PadToken::South, psx::PadBit::kCross},
    {SDL_GAMEPAD_BUTTON_EAST, psx::PadToken::East, psx::PadBit::kCircle},
    {SDL_GAMEPAD_BUTTON_WEST, psx::PadToken::West, psx::PadBit::kSquare},
    {SDL_GAMEPAD_BUTTON_NORTH, psx::PadToken::North, psx::PadBit::kTriangle},
    {SDL_GAMEPAD_BUTTON_DPAD_UP, psx::PadToken::DpadUp, psx::PadBit::kUp},
    {SDL_GAMEPAD_BUTTON_DPAD_DOWN, psx::PadToken::DpadDown, psx::PadBit::kDown},
    {SDL_GAMEPAD_BUTTON_DPAD_LEFT, psx::PadToken::DpadLeft, psx::PadBit::kLeft},
    {SDL_GAMEPAD_BUTTON_DPAD_RIGHT, psx::PadToken::DpadRight, psx::PadBit::kRight},
    {SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, psx::PadToken::LeftShoulder, psx::PadBit::kL1},
    {SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, psx::PadToken::RightShoulder, psx::PadBit::kR1},
    {SDL_GAMEPAD_BUTTON_LEFT_STICK, psx::PadToken::LeftStick, psx::PadBit::kL3},
    {SDL_GAMEPAD_BUTTON_RIGHT_STICK, psx::PadToken::RightStick, psx::PadBit::kR3},
    {SDL_GAMEPAD_BUTTON_START, psx::PadToken::Start, psx::PadBit::kStart},
    {SDL_GAMEPAD_BUTTON_BACK, psx::PadToken::Back, psx::PadBit::kSelect},
    {SDL_GAMEPAD_BUTTON_GUIDE, psx::PadToken::Guide, 0U},
}};
} // namespace

std::uint16_t PollDefaultKeyboard()
{
    static const auto s_scancodes = []
    {
        std::array<SDL_Scancode, psx::kDefaultPadBindings.size()> out{};
        for (std::size_t i = 0U; i < psx::kDefaultPadBindings.size(); ++i)
        {
            out[i] = SDL_GetScancodeFromName(std::string(psx::kDefaultPadBindings[i].key).c_str());
        }
        return out;
    }();
    int n = 0;
    const bool* keys = SDL_GetKeyboardState(&n);
    std::uint16_t mask = 0U;
    for (std::size_t i = 0U; keys != nullptr && i < s_scancodes.size(); ++i)
    {
        if (const int sc = static_cast<int>(s_scancodes[i]); sc > 0 && sc < n && keys[sc])
        {
            mask |= psx::kDefaultPadBindings[i].bit;
        }
    }
    return mask;
}

void MergeGamepadState(SDL_Gamepad* pad, psx::PadDeviceState& out)
{
    for (const PadBtnEntry& e : kGamepadTable)
    {
        out.buttons[static_cast<std::size_t>(e.tok)] |= SDL_GetGamepadButton(pad, e.sdl);
    }
    const auto pick = [](float sx, float sy, float& dx, float& dy)
    {
        if ((sx * sx) + (sy * sy) > (dx * dx) + (dy * dy))
        {
            dx = sx;
            dy = sy;
        }
    };
    pick(NormAxis(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTX)),
         NormAxis(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTY)), out.left_x, out.left_y);
    pick(NormAxis(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHTX)),
         NormAxis(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHTY)), out.right_x, out.right_y);
    out.left_trigger = std::max(out.left_trigger,
                                NormAxis(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFT_TRIGGER)));
    out.right_trigger = std::max(out.right_trigger,
                                 NormAxis(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER)));
}

template <typename Fn> void ForEachGamepadId(Fn&& fn)
{
    int n = 0;
    const core::UniqueHandle<SDL_JoystickID, SDLFreeDeleter> ids(SDL_GetGamepads(&n));
    for (int i = 0; ids && i < n; ++i)
    {
        fn(ids.get()[i]);
    }
}

psx::PadDeviceState SampleAnyGamepad()
{
    psx::PadDeviceState out{};
    ForEachGamepadId(
        [&](SDL_JoystickID id)
        {
            SDL_Gamepad* existing = SDL_GetGamepadFromID(id);
            SDL_Gamepad* gp = existing != nullptr ? existing : SDL_OpenGamepad(id);
            if (gp != nullptr)
            {
                MergeGamepadState(gp, out);
                if (existing == nullptr)
                {
                    SDL_CloseGamepad(gp);
                }
            }
        });
    return out;
}

std::uint16_t PadStateToDigital(const psx::PadDeviceState& s) noexcept
{
    std::uint16_t mask = 0U;
    const auto add = [&](bool on, std::uint16_t bit)
    { mask = static_cast<std::uint16_t>(mask | (on ? bit : 0U)); };
    for (const PadBtnEntry& e : kGamepadTable)
    {
        add(s.buttons[static_cast<std::size_t>(e.tok)], e.bit);
    }
    add(s.left_x < -kDigitalThreshold, psx::PadBit::kLeft);
    add(s.left_x > kDigitalThreshold, psx::PadBit::kRight);
    add(s.left_y < -kDigitalThreshold, psx::PadBit::kUp);
    add(s.left_y > kDigitalThreshold, psx::PadBit::kDown);
    add(s.left_trigger > kDigitalThreshold, psx::PadBit::kL2);
    add(s.right_trigger > kDigitalThreshold, psx::PadBit::kR2);
    return mask;
}

void GamepadPool::Deleter::operator()(SDL_Gamepad* pad) const noexcept
{
    SDL_CloseGamepad(pad);
}

bool GamepadPool::OpenConnected(bool log_events)
{
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "0");
#if defined(__linux__)
    for (const char* hint : {SDL_HINT_HIDAPI_LIBUSB, SDL_HINT_HIDAPI_UDEV,
                             SDL_HINT_JOYSTICK_HIDAPI_8BITDO, SDL_HINT_JOYSTICK_HIDAPI})
    {
        SDL_SetHintWithPriority(hint, "0", SDL_HINT_DEFAULT);
    }
    SDL_SetHintWithPriority("SDL_JOYSTICK_DISABLE_UDEV", "1", SDL_HINT_DEFAULT);
#endif
    const bool ok = SDL_WasInit(SDL_INIT_GAMEPAD) != 0U || SDL_InitSubSystem(SDL_INIT_GAMEPAD);
    ForEachGamepadId([&](SDL_JoystickID id)
                     { (void)Add(static_cast<std::uint32_t>(id), log_events); });
    return ok;
}

void GamepadPool::Close()
{
    m_pads = {};
    m_count = 0U;
}

bool GamepadPool::HasId(std::uint32_t id) const noexcept
{
    return std::ranges::any_of(std::span(m_pads.data(), m_count),
                               [id](const Slot& s) { return s.id == id; });
}

SDL_Gamepad* GamepadPool::Add(std::uint32_t id, bool log_events)
{
    if (HasId(id))
    {
        return nullptr;
    }
    if (m_count >= kMaxGamepads)
    {
        if (log_events)
        {
            core::Log::Warn("input", "ignoring gamepad {}: max {} pads connected", id,
                            kMaxGamepads);
        }
        return nullptr;
    }
    SDL_Gamepad* pad = SDL_OpenGamepad(static_cast<SDL_JoystickID>(id));
    if (pad == nullptr)
    {
        if (log_events)
        {
            core::Log::Warn("input", "cannot open gamepad {}", id);
        }
        return nullptr;
    }
    if (log_events)
    {
        core::Log::Info("input", "gamepad connected: \"{}\"", PadName(pad));
    }
    m_pads[m_count++] = Slot{.id = id, .pad = core::UniqueHandle<SDL_Gamepad, Deleter>(pad)};
    return pad;
}

bool GamepadPool::Remove(std::uint32_t id, bool log_events)
{
    for (std::size_t i = 0U; i < m_count; ++i)
    {
        if (m_pads[i].id != id)
        {
            continue;
        }
        if (log_events)
        {
            core::Log::Info("input", "gamepad disconnected: \"{}\"", PadName(m_pads[i].pad.get()));
        }
        std::move(m_pads.begin() + static_cast<std::ptrdiff_t>(i + 1U),
                  m_pads.begin() + static_cast<std::ptrdiff_t>(m_count),
                  m_pads.begin() + static_cast<std::ptrdiff_t>(i));
        m_pads[--m_count] = Slot{};
        return true;
    }
    return false;
}

int GamepadPool::ConnectedCount() const noexcept
{
    return static_cast<int>(
        std::ranges::count_if(std::span(m_pads.data(), m_count), [](const Slot& s)
                              { return s.pad && SDL_GamepadConnected(s.pad.get()); }));
}

psx::PadKind GamepadPool::ActiveKind() const noexcept
{
    if (m_count == 0U || !m_pads[0].pad)
    {
        return psx::PadKind::Other;
    }
    switch (SDL_GetGamepadType(m_pads[0].pad.get()))
    {
    case SDL_GAMEPAD_TYPE_PS3:
    case SDL_GAMEPAD_TYPE_PS4:
    case SDL_GAMEPAD_TYPE_PS5:
        return psx::PadKind::PlayStation;
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO:
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_LEFT:
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT:
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR:
        return psx::PadKind::Switch;
    case SDL_GAMEPAD_TYPE_XBOX360:
    case SDL_GAMEPAD_TYPE_XBOXONE:
        return psx::PadKind::Xbox;
    default:
        return psx::PadKind::Other;
    }
}

int GamepadPool::Sample(psx::PadDeviceState& out) const
{
    int connected = 0;
    for (std::size_t i = 0U; i < m_count; ++i)
    {
        if (m_pads[i].pad && SDL_GamepadConnected(m_pads[i].pad.get()))
        {
            ++connected;
            MergeGamepadState(m_pads[i].pad.get(), out);
        }
    }
    return connected;
}

namespace
{
struct TouchRectZone
{
    float x0;
    float y0;
    float x1;
    float y1;
    std::uint16_t bit;
};

struct TouchCrossZone
{
    float x0;
    float x1;
    float cx;
    float cy;
    std::uint16_t left;
    std::uint16_t right;
    std::uint16_t up;
    std::uint16_t down;
};

constexpr float kTouchCrossTop = 0.45F;
constexpr float kTouchDeadzone = 0.025F;
constexpr std::array<TouchRectZone, 6> kTouchRectZones = {{
    {0.00F, 0.00F, 0.14F, 0.25F, psx::PadBit::kL2},
    {0.14F, 0.00F, 0.30F, 0.25F, psx::PadBit::kL1},
    {0.70F, 0.00F, 0.86F, 0.25F, psx::PadBit::kR1},
    {0.86F, 0.00F, 1.00F, 0.25F, psx::PadBit::kR2},
    {0.35F, 0.80F, 0.50F, 1.00F, psx::PadBit::kSelect},
    {0.50F, 0.80F, 0.65F, 1.00F, psx::PadBit::kStart},
}};
constexpr std::array<TouchCrossZone, 2> kTouchCrossZones = {{
    {0.00F, 0.30F, 0.15F, 0.72F, psx::PadBit::kLeft, psx::PadBit::kRight, psx::PadBit::kUp,
     psx::PadBit::kDown},
    {0.70F, 1.00F, 0.85F, 0.72F, psx::PadBit::kSquare, psx::PadBit::kCircle, psx::PadBit::kTriangle,
     psx::PadBit::kCross},
}};

std::uint16_t MatchCrossZone(const TouchCrossZone& c, float x, float y) noexcept
{
    const float dx = x - c.cx;
    const float dy = y - c.cy;
    if (std::fabs(dx) < kTouchDeadzone && std::fabs(dy) < kTouchDeadzone)
    {
        return 0U;
    }
    if (std::fabs(dx) >= std::fabs(dy))
    {
        return dx < 0.0F ? c.left : c.right;
    }
    return dy < 0.0F ? c.up : c.down;
}
} // namespace

std::uint16_t TouchPointToPadBit(float x, float y) noexcept
{
    for (const TouchRectZone& z : kTouchRectZones)
    {
        if (x >= z.x0 && x < z.x1 && y >= z.y0 && y <= z.y1)
        {
            return z.bit;
        }
    }
    if (y < kTouchCrossTop)
    {
        return 0U;
    }
    for (const TouchCrossZone& c : kTouchCrossZones)
    {
        if (x >= c.x0 && x <= c.x1)
        {
            return MatchCrossZone(c, x, y);
        }
    }
    return 0U;
}

namespace
{
void HandleHostKeyDown(const SDL_KeyboardEvent& key)
{
    if (key.repeat)
    {
        return;
    }
    const bool alt = (key.mod & SDL_KMOD_ALT) != 0U;
    if (key.key == SDLK_ESCAPE)
    {
        RequestQuit();
    }
    else if (key.key == SDLK_F11 || (alt && key.key == SDLK_RETURN))
    {
        ToggleFullscreen();
    }
}
} // namespace

DefaultPadHost::DefaultPadHost()
{
    (void)m_pads.OpenConnected();
    SetHostEventListener(HostEventPriority::Input, this);
}

DefaultPadHost::~DefaultPadHost()
{
    RemoveHostEventListener(HostEventPriority::Input, this);
}

void DefaultPadHost::UpdateFinger(std::uint64_t id, float x, float y) noexcept
{
    for (std::size_t i = 0U; i < m_finger_count; ++i)
    {
        if (m_fingers[i].id == id)
        {
            m_fingers[i].x = x;
            m_fingers[i].y = y;
            return;
        }
    }
    if (m_finger_count < kMaxTouchFingers)
    {
        m_fingers[m_finger_count++] = TouchFinger{.id = id, .x = x, .y = y};
    }
}

void DefaultPadHost::ReleaseFinger(std::uint64_t id) noexcept
{
    for (std::size_t i = 0U; i < m_finger_count; ++i)
    {
        if (m_fingers[i].id == id)
        {
            m_fingers[i] = m_fingers[--m_finger_count];
            return;
        }
    }
}

std::uint16_t DefaultPadHost::PollTouch() const noexcept
{
    std::uint16_t mask = 0U;
    for (std::size_t i = 0U; i < m_finger_count; ++i)
    {
        mask =
            static_cast<std::uint16_t>(mask | TouchPointToPadBit(m_fingers[i].x, m_fingers[i].y));
    }
    return mask;
}

void DefaultPadHost::OnEvent(const SDL_Event& event)
{
    if (event.type == SDL_EVENT_GAMEPAD_ADDED)
    {
        (void)m_pads.Add(static_cast<std::uint32_t>(event.gdevice.which));
    }
    else if (event.type == SDL_EVENT_GAMEPAD_REMOVED)
    {
        (void)m_pads.Remove(static_cast<std::uint32_t>(event.gdevice.which));
    }
    else if (event.type == SDL_EVENT_KEY_DOWN)
    {
        HandleHostKeyDown(event.key);
    }
    else if (event.type == SDL_EVENT_FINGER_DOWN || event.type == SDL_EVENT_FINGER_MOTION)
    {
        UpdateFinger(static_cast<std::uint64_t>(event.tfinger.fingerID), event.tfinger.x,
                     event.tfinger.y);
    }
    else if (event.type == SDL_EVENT_FINGER_UP || event.type == SDL_EVENT_FINGER_CANCELED)
    {
        ReleaseFinger(static_cast<std::uint64_t>(event.tfinger.fingerID));
    }
}

std::uint16_t DefaultPadHost::PollPort1() const
{
    if (!IsWindowFocused())
    {
        return 0U;
    }
    psx::PadDeviceState snap{};
    const int connected = m_pads.Sample(snap);
    auto mask = static_cast<std::uint16_t>(PollDefaultKeyboard() | PadStateToDigital(snap));
    if (connected == 0 && m_finger_count > 0U)
    {
        mask = static_cast<std::uint16_t>(mask | PollTouch());
    }
    return mask;
}

} // namespace frontend
