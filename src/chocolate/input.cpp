#include "chocolate/input.h"

#include "psx/pad_bits.h"

#include "core/log.h"
#include "core/raii.h"
#include "core/strings.h"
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
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace chocolate
{
namespace
{

constexpr int kDecimalBase = 10;
constexpr std::int64_t kTapVBlanks = 8;
constexpr int kStickDeadzone = 16384;
constexpr int kTriggerDeadzone = 16384;
constexpr std::size_t kMinWaitWords = 3U;
constexpr std::size_t kPressAmountOffset = 3U;

struct SDLFreeDeleter
{
    void operator()(void* ptr) const noexcept { SDL_free(ptr); }
};

bool ParseInt64(std::string_view text, std::int64_t& out) noexcept
{
    if (text.empty())
    {
        return false;
    }
    const auto [ptr, ec] =
        std::from_chars(text.data(), text.data() + text.size(), out, kDecimalBase);
    return ec == std::errc{} && ptr == text.data() + text.size();
}

std::uint16_t ButtonMaskByName(std::string_view name)
{
    const std::string lower = core::LowerAscii(name);
    static constexpr std::array<std::pair<std::string_view, std::uint16_t>, 14> kNames = {{
        {"up", psx::PadBit::kUp},
        {"down", psx::PadBit::kDown},
        {"left", psx::PadBit::kLeft},
        {"right", psx::PadBit::kRight},
        {"cross", psx::PadBit::kCross},
        {"circle", psx::PadBit::kCircle},
        {"square", psx::PadBit::kSquare},
        {"triangle", psx::PadBit::kTriangle},
        {"l1", psx::PadBit::kL1},
        {"r1", psx::PadBit::kR1},
        {"l2", psx::PadBit::kL2},
        {"r2", psx::PadBit::kR2},
        {"start", psx::PadBit::kStart},
        {"select", psx::PadBit::kSelect},
    }};
    for (const auto& [label, bit] : kNames)
    {
        if (label == lower)
        {
            return bit;
        }
    }
    return 0U;
}

std::uint16_t ParseButtonList(std::string_view text)
{
    std::uint16_t mask = 0U;
    while (!text.empty())
    {
        const std::size_t sep = text.find_first_of(",+");
        const std::string_view tok = core::TrimAscii(text.substr(0, sep));
        mask |= ButtonMaskByName(tok);
        text.remove_prefix(sep == std::string_view::npos ? text.size() : sep + 1U);
    }
    return mask;
}

std::vector<std::string_view> SplitWords(std::string_view line)
{
    std::vector<std::string_view> words;
    std::size_t i = 0U;
    while (i < line.size())
    {
        while (i < line.size() && (line[i] == ' ' || line[i] == '\t' || line[i] == '\r'))
        {
            ++i;
        }
        const std::size_t start = i;
        while (i < line.size() && line[i] != ' ' && line[i] != '\t' && line[i] != '\r')
        {
            ++i;
        }
        if (i > start)
        {
            words.push_back(line.substr(start, i - start));
        }
    }
    return words;
}

bool ParseRangeToken(std::string_view token, ScriptAction& out)
{
    const std::size_t colon = token.find(':');
    if (colon == std::string_view::npos)
    {
        return false;
    }
    const std::string_view span_part = token.substr(0, colon);
    const std::string_view btn_part = token.substr(colon + 1U);
    const std::size_t dash = span_part.find('-');
    std::int64_t first = 0;
    std::int64_t last = 0;
    if (dash == std::string_view::npos)
    {
        if (!ParseInt64(span_part, first))
        {
            return false;
        }
        last = first;
    }
    else if (!ParseInt64(span_part.substr(0, dash), first) ||
             !ParseInt64(span_part.substr(dash + 1U), last))
    {
        return false;
    }
    out = ScriptAction{
        .kind = ScriptAction::Kind::AtRange,
        .start = first,
        .end = last,
        .mask = ParseButtonList(btn_part),
    };
    return true;
}

bool ParseWaitLine(const std::vector<std::string_view>& words, ScriptAction& out)
{
    if (words.size() < kMinWaitWords)
    {
        return false;
    }
    if (words[1] == "vblanks")
    {
        std::int64_t count = 0;
        if (!ParseInt64(words[2], count))
        {
            return false;
        }
        out = ScriptAction{.kind = ScriptAction::Kind::WaitVBlanks, .start = count};
        return true;
    }
    if (words[1] == "image")
    {
        out = ScriptAction{.kind = ScriptAction::Kind::WaitImage,
                           .image = "image:" + std::string(words[2])};
        return true;
    }
    return false;
}

bool ParseHoldLine(const std::vector<std::string_view>& words, ScriptAction& out)
{
    std::uint16_t mask = 0U;
    std::size_t i = 1U;
    while (i < words.size() && words[i] != "for")
    {
        mask |= ButtonMaskByName(words[i++]);
    }
    std::int64_t count = 0;
    if (i + 1U >= words.size() || !ParseInt64(words[i + 1U], count))
    {
        return false;
    }
    out = ScriptAction{.kind = ScriptAction::Kind::Hold, .start = count, .mask = mask};
    return true;
}

bool ParsePressLine(const std::vector<std::string_view>& words, ScriptAction& out)
{
    std::uint16_t mask = 0U;
    std::size_t i = 1U;
    while (i < words.size() && words[i] != "every")
    {
        mask |= ButtonMaskByName(words[i++]);
    }
    std::int64_t period = 0;
    std::int64_t amount = 0;
    if (i + kPressAmountOffset >= words.size() || words[i + 2U] != "for" ||
        !ParseInt64(words[i + 1U], period) || !ParseInt64(words[i + kPressAmountOffset], amount) ||
        period <= 0)
    {
        return false;
    }
    out = ScriptAction{
        .kind = ScriptAction::Kind::PressEvery,
        .start = amount,
        .period = period,
        .mask = mask,
    };
    return true;
}

std::uint16_t SampleGamepad(SDL_Gamepad* pad)
{
    static constexpr std::array<std::pair<SDL_GamepadButton, std::uint16_t>, 12> kButtons = {{
        {SDL_GAMEPAD_BUTTON_SOUTH, psx::PadBit::kCross},
        {SDL_GAMEPAD_BUTTON_EAST, psx::PadBit::kCircle},
        {SDL_GAMEPAD_BUTTON_WEST, psx::PadBit::kSquare},
        {SDL_GAMEPAD_BUTTON_NORTH, psx::PadBit::kTriangle},
        {SDL_GAMEPAD_BUTTON_DPAD_UP, psx::PadBit::kUp},
        {SDL_GAMEPAD_BUTTON_DPAD_DOWN, psx::PadBit::kDown},
        {SDL_GAMEPAD_BUTTON_DPAD_LEFT, psx::PadBit::kLeft},
        {SDL_GAMEPAD_BUTTON_DPAD_RIGHT, psx::PadBit::kRight},
        {SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, psx::PadBit::kL1},
        {SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, psx::PadBit::kR1},
        {SDL_GAMEPAD_BUTTON_START, psx::PadBit::kStart},
        {SDL_GAMEPAD_BUTTON_BACK, psx::PadBit::kSelect},
    }};
    std::uint16_t mask = 0U;
    for (const auto& [btn, bit] : kButtons)
    {
        if (SDL_GetGamepadButton(pad, btn))
        {
            mask |= bit;
        }
    }
    const int lx = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTX);
    const int ly = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTY);
    if (lx < -kStickDeadzone)
    {
        mask |= psx::PadBit::kLeft;
    }
    else if (lx > kStickDeadzone)
    {
        mask |= psx::PadBit::kRight;
    }
    if (ly < -kStickDeadzone)
    {
        mask |= psx::PadBit::kUp;
    }
    else if (ly > kStickDeadzone)
    {
        mask |= psx::PadBit::kDown;
    }
    if (SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFT_TRIGGER) > kTriggerDeadzone)
    {
        mask |= psx::PadBit::kL2;
    }
    if (SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) > kTriggerDeadzone)
    {
        mask |= psx::PadBit::kR2;
    }
    return mask;
}

bool ParseScriptLine(const std::vector<std::string_view>& words, ScriptAction& out)
{
    if (words.empty())
    {
        return false;
    }
    if (words[0] == "wait")
    {
        return ParseWaitLine(words, out);
    }
    if (words[0] == "hold")
    {
        return ParseHoldLine(words, out);
    }
    if (words[0] == "press")
    {
        return ParsePressLine(words, out);
    }
    return ParseRangeToken(words[0], out);
}

std::uint16_t ActiveMaskForAction(const ScriptAction& a, std::int64_t vblank, std::int64_t cursor,
                                  std::uint16_t range_mask) noexcept
{
    if (a.kind == ScriptAction::Kind::Hold)
    {
        return static_cast<std::uint16_t>(range_mask | a.mask);
    }
    if (a.kind == ScriptAction::Kind::PressEvery && ((vblank - cursor) % a.period) < kTapVBlanks)
    {
        return static_cast<std::uint16_t>(range_mask | a.mask);
    }
    return range_mask;
}

std::optional<std::uint16_t> StepSequentialAction(const ScriptAction& a, std::int64_t vblank,
                                                  std::uint16_t range_mask, EventLookupFn lookup,
                                                  void* ctx, std::int64_t& cursor) noexcept
{
    if (a.kind == ScriptAction::Kind::WaitImage)
    {
        const auto at = lookup != nullptr ? lookup(a.image, ctx) : std::nullopt;
        if (!at)
        {
            return range_mask;
        }
        cursor = std::max(cursor, *at);
        return std::nullopt;
    }
    if (vblank < cursor + a.start)
    {
        return ActiveMaskForAction(a, vblank, cursor, range_mask);
    }
    cursor += a.start;
    return std::nullopt;
}

} // namespace

bool ParseInputScript(std::string_view text, InputScript& out)
{
    out.actions.clear();
    std::size_t pos = 0U;
    while (pos < text.size())
    {
        const std::size_t nl = text.find('\n', pos);
        std::string_view line =
            nl == std::string_view::npos ? text.substr(pos) : text.substr(pos, nl - pos);
        pos = nl == std::string_view::npos ? text.size() : nl + 1U;
        if (const std::size_t hash = line.find('#'); hash != std::string_view::npos)
        {
            line = line.substr(0, hash);
        }
        ScriptAction action{};
        if (ParseScriptLine(SplitWords(line), action))
        {
            out.actions.push_back(std::move(action));
        }
    }
    return true;
}

std::uint16_t SampleInputScript(const InputScript& script, std::int64_t vblank,
                                EventLookupFn lookup, void* ctx) noexcept
{
    std::uint16_t range_mask = 0U;
    std::int64_t cursor = 0;
    for (const ScriptAction& a : script.actions)
    {
        if (a.kind == ScriptAction::Kind::AtRange)
        {
            if (vblank >= a.start && vblank <= a.end)
            {
                range_mask |= a.mask;
            }
            continue;
        }
        if (const auto result = StepSequentialAction(a, vblank, range_mask, lookup, ctx, cursor))
        {
            return *result;
        }
    }
    return range_mask;
}

void ChocolateInput::GamepadDeleter::operator()(SDL_Gamepad* pad) const noexcept
{
    SDL_CloseGamepad(pad);
}

ChocolateInput::~ChocolateInput()
{
    Close();
}

void ChocolateInput::Open(bool initial_integer_scale)
{
    Close();
    m_integer_scale = initial_integer_scale;
    m_scale_dirty = false;
    m_active = true;
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "0");
    if (!SDL_WasInit(SDL_INIT_GAMEPAD) && !SDL_InitSubSystem(SDL_INIT_GAMEPAD))
    {
        core::Log::Warn("input", "gamepad init failed; using keyboard only");
    }
    int count = 0;
    if (const core::UniqueHandle<SDL_JoystickID, SDLFreeDeleter> ids(SDL_GetGamepads(&count)); ids)
    {
        for (int i = 0; i < count; ++i)
        {
            AddGamepad(static_cast<std::uint32_t>(ids.get()[i]));
        }
    }
    psx::SetHostEventListener(psx::HostEventPriority::Input, this);
}

void ChocolateInput::Close()
{
    if (m_active)
    {
        psx::RemoveHostEventListener(psx::HostEventPriority::Input, this);
        m_active = false;
    }
    for (std::size_t i = 0; i < m_pad_count; ++i)
    {
        m_pads[i] = PadSlot{};
    }
    m_pad_count = 0U;
}

void ChocolateInput::AddGamepad(std::uint32_t id)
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
        return;
    }
    if (SDL_Gamepad* pad = SDL_OpenGamepad(static_cast<SDL_JoystickID>(id)))
    {
        m_pads[m_pad_count++] =
            PadSlot{.id = id, .pad = core::UniqueHandle<SDL_Gamepad, GamepadDeleter>(pad)};
    }
}

void ChocolateInput::RemoveGamepad(std::uint32_t id)
{
    for (std::size_t i = 0; i < m_pad_count; ++i)
    {
        if (m_pads[i].id != id)
        {
            continue;
        }
        for (std::size_t j = i + 1U; j < m_pad_count; ++j)
        {
            m_pads[j - 1U] = std::move(m_pads[j]);
        }
        m_pads[--m_pad_count] = PadSlot{};
        return;
    }
}

void ChocolateInput::OnEvent(const SDL_Event& event)
{
    if (!m_active)
    {
        return;
    }
    if (event.type == SDL_EVENT_GAMEPAD_ADDED)
    {
        AddGamepad(static_cast<std::uint32_t>(event.gdevice.which));
    }
    else if (event.type == SDL_EVENT_GAMEPAD_REMOVED)
    {
        RemoveGamepad(static_cast<std::uint32_t>(event.gdevice.which));
    }
    else if (event.type == SDL_EVENT_KEY_DOWN && !event.key.repeat)
    {
        const bool alt = (event.key.mod & SDL_KMOD_ALT) != 0U;
        if (event.key.key == SDLK_ESCAPE)
        {
            psx::RequestQuit();
        }
        else if (event.key.key == SDLK_F11 || (alt && event.key.key == SDLK_RETURN))
        {
            psx::SetFullscreen(!psx::IsFullscreen());
        }
        else if (event.key.key == SDLK_F10)
        {
            m_integer_scale = !m_integer_scale;
            m_scale_dirty = true;
        }
    }
}

bool ChocolateInput::ConsumeScaleToggle(bool& integer_scale_out) noexcept
{
    if (!m_scale_dirty)
    {
        return false;
    }
    m_scale_dirty = false;
    integer_scale_out = m_integer_scale;
    return true;
}

std::uint16_t ChocolateInput::PollGamepads() const
{
    std::uint16_t mask = 0U;
    for (std::size_t i = 0; i < m_pad_count; ++i)
    {
        if (m_pads[i].pad && SDL_GamepadConnected(m_pads[i].pad.get()))
        {
            mask |= SampleGamepad(m_pads[i].pad.get());
        }
    }
    return mask;
}

std::uint16_t ChocolateInput::PollKeyboard()
{
    int count = 0;
    const bool* keys = SDL_GetKeyboardState(&count);
    if (keys == nullptr || count <= 0)
    {
        return 0U;
    }
    static constexpr std::array<std::pair<SDL_Scancode, std::uint16_t>, 15> kKeyMap = {{
        {SDL_SCANCODE_UP, psx::PadBit::kUp},
        {SDL_SCANCODE_DOWN, psx::PadBit::kDown},
        {SDL_SCANCODE_LEFT, psx::PadBit::kLeft},
        {SDL_SCANCODE_RIGHT, psx::PadBit::kRight},
        {SDL_SCANCODE_Z, psx::PadBit::kCross},
        {SDL_SCANCODE_X, psx::PadBit::kCircle},
        {SDL_SCANCODE_A, psx::PadBit::kSquare},
        {SDL_SCANCODE_S, psx::PadBit::kTriangle},
        {SDL_SCANCODE_Q, psx::PadBit::kL1},
        {SDL_SCANCODE_W, psx::PadBit::kR1},
        {SDL_SCANCODE_E, psx::PadBit::kL2},
        {SDL_SCANCODE_R, psx::PadBit::kR2},
        {SDL_SCANCODE_RETURN, psx::PadBit::kStart},
        {SDL_SCANCODE_RSHIFT, psx::PadBit::kSelect},
        {SDL_SCANCODE_BACKSPACE, psx::PadBit::kSelect},
    }};
    std::uint16_t mask = 0U;
    for (const auto& [sc, bit] : kKeyMap)
    {
        const auto idx = static_cast<int>(sc);
        if (idx >= 0 && idx < count && keys[idx])
        {
            mask |= bit;
        }
    }
    return mask;
}

std::uint16_t ChocolateInput::PollPort1()
{
    if (!m_active || !psx::IsWindowFocused())
    {
        return 0U;
    }
    return static_cast<std::uint16_t>(PollKeyboard() | PollGamepads());
}

} // namespace chocolate
