#include "engine/keybindings.h"

#include "psx/pad_bits.h"

#include "core/fs.h"
#include "core/log.h"
#include "core/strings.h"
#include "engine/options.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <iterator>
#include <limits>
#include <optional>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#define TOML_EXCEPTIONS 0
#include <toml++/toml.hpp>

namespace engine
{
namespace
{
constexpr float kMaxStickThreshold = 0.95F;
constexpr float kMinTriggerThreshold = 0.05F;
constexpr std::uint32_t kLow16Mask = 0xFFFFU;
constexpr int kHexBase = 16;
constexpr int kDecimalBase = 10;

constexpr std::array<ActionSpec, kInputActionCount> kActionSpecs = {{
    {InputAction::Up, "up", "Up", "dpad_up, left_stick_up", "RetroArch / DuckStation", true},
    {InputAction::Down, "down", "Down", "dpad_down, left_stick_down", "RetroArch / DuckStation",
     true},
    {InputAction::Left, "left", "Left", "dpad_left, left_stick_left", "RetroArch / DuckStation",
     true},
    {InputAction::Right, "right", "Right", "dpad_right, left_stick_right",
     "RetroArch / DuckStation", true},
    {InputAction::Cross, "cross", "Z", "south", "RetroArch / PS1", true},
    {InputAction::Circle, "circle", "X", "east", "RetroArch / PS1", true},
    {InputAction::Square, "square", "A", "west", "RetroArch / PS1", true},
    {InputAction::Triangle, "triangle", "S", "north", "RetroArch / PS1", true},
    {InputAction::L1, "l1", "Q", "left_shoulder, right_stick_left", "RetroArch / camera turn",
     true},
    {InputAction::R1, "r1", "W", "right_shoulder, right_stick_right", "RetroArch / camera turn",
     true},
    {InputAction::L2, "l2", "1", "left_trigger", "RetroArch / SDL", true},
    {InputAction::R2, "r2", "2", "right_trigger", "RetroArch / SDL", true},
    {InputAction::L3, "l3", "3", "left_stick", "PS1 / SDL", true},
    {InputAction::R3, "r3", "4", "right_stick", "PS1 / SDL", true},
    {InputAction::Start, "start", "Return", "start", "RetroArch / PS1", true},
    {InputAction::Select, "select", "Backspace", "back", "PlayStation / SDL", true},
    {InputAction::Menu, "menu", "Escape", "left_stick+right_stick", "RetroArch / Steam", false},
    {InputAction::Help, "help", "F1", "back+start", "Desktop / RetroArch", false},
    {InputAction::Radial, "radial", "G", "right_stick", "Quick radial menu", false},
    {InputAction::FastForward, "fast_forward", "Tab", "", "Fast-forward speed toggle/hold", false},
    {InputAction::QuickSave, "quick_save", "F5", "", "Quick save active state slot", false},
    {InputAction::QuickLoad, "quick_load", "F7", "", "Quick load active state slot", false},
    {InputAction::PrevSlot, "prev_slot", "F2", "", "Previous save state slot", false},
    {InputAction::NextSlot, "next_slot", "F3", "", "Next save state slot", false},
    {InputAction::Rewind, "rewind", "F4", "", "Open rewind timeline bar", false},
    {InputAction::Fullscreen, "fullscreen", "F11, Alt+Return", "", "Toggle fullscreen display",
     false},
    {InputAction::Screenshot, "screenshot", "F12", "", "Save PNG screenshot", false},
    {InputAction::Pause, "pause", "P", "", "Toggle quick pause", false},
    {InputAction::SoftReset, "soft_reset", "Ctrl+R", "", "Soft reset game", false},
    {InputAction::FastForwardCycle, "fast_forward_cycle", "Shift+Tab", "",
     "Cycle fast-forward multiplier", false},
    {InputAction::MetricsHud, "metrics_hud", "F8", "", "Cycle live metrics HUD mode", false},
}};

constexpr std::array<PadChipSpec, 14> kPadInputChips = {{
    {psx::PadBit::kUp, "U"},
    {psx::PadBit::kDown, "D"},
    {psx::PadBit::kLeft, "L"},
    {psx::PadBit::kRight, "R"},
    {psx::PadBit::kCross, "X"},
    {psx::PadBit::kCircle, "O"},
    {psx::PadBit::kSquare, "[]"},
    {psx::PadBit::kTriangle, "/\\"},
    {psx::PadBit::kL1, "L1"},
    {psx::PadBit::kR1, "R1"},
    {psx::PadBit::kL2, "L2"},
    {psx::PadBit::kR2, "R2"},
    {psx::PadBit::kSelect, "SL"},
    {psx::PadBit::kStart, "ST"},
}};

constexpr std::array<InputSettingSpec, 4> kInputSettingSpecs = {{
    {"left_deadzone", SettingClass::Comfort, kDefaultLeftDeadzone, 0.0F, kMaxStickThreshold,
     "Left stick dead zone before a direction engages"},
    {"left_diagonal", SettingClass::Comfort, kDefaultLeftDiagonal, 0.0F, kMaxStickThreshold,
     "Left stick off-axis threshold for diagonal directions"},
    {"right_deadzone", SettingClass::Comfort, kDefaultRightDeadzone, 0.0F, kMaxStickThreshold,
     "Right stick dead zone for L1/R1 camera turn"},
    {"trigger_threshold", SettingClass::Comfort, kDefaultTriggerThreshold, kMinTriggerThreshold,
     kMaxStickThreshold, "Analog trigger threshold for L2/R2"},
}};

struct TokenEntry
{
    std::string_view name;
    PadToken token = PadToken::None;
};

constexpr std::array<TokenEntry, kPadTokenCount - 1> kPadTokens = {{
    {"south", PadToken::South},
    {"east", PadToken::East},
    {"west", PadToken::West},
    {"north", PadToken::North},
    {"dpad_up", PadToken::DpadUp},
    {"dpad_down", PadToken::DpadDown},
    {"dpad_left", PadToken::DpadLeft},
    {"dpad_right", PadToken::DpadRight},
    {"left_shoulder", PadToken::LeftShoulder},
    {"right_shoulder", PadToken::RightShoulder},
    {"left_trigger", PadToken::LeftTrigger},
    {"right_trigger", PadToken::RightTrigger},
    {"left_stick", PadToken::LeftStick},
    {"right_stick", PadToken::RightStick},
    {"start", PadToken::Start},
    {"back", PadToken::Back},
    {"guide", PadToken::Guide},
    {"left_stick_up", PadToken::LeftStickUp},
    {"left_stick_down", PadToken::LeftStickDown},
    {"left_stick_left", PadToken::LeftStickLeft},
    {"left_stick_right", PadToken::LeftStickRight},
    {"right_stick_up", PadToken::RightStickUp},
    {"right_stick_down", PadToken::RightStickDown},
    {"right_stick_left", PadToken::RightStickLeft},
    {"right_stick_right", PadToken::RightStickRight},
}};

std::vector<std::string> SplitCsvOwned(std::string_view text)
{
    std::vector<std::string> out;
    for (const std::string_view part : core::SplitTrimmed(text, ','))
    {
        out.emplace_back(part);
    }
    return out;
}

std::size_t FindActionIndex(std::string_view name)
{
    for (const ActionSpec& spec : kActionSpecs)
    {
        if (spec.name == name)
        {
            return static_cast<std::size_t>(spec.action);
        }
    }
    return kInputActionCount;
}

bool ReadStringList(const toml::node& node, std::vector<std::string>& out)
{
    out.clear();
    if (const auto value = node.value<std::string>())
    {
        if (!value->empty())
        {
            out.push_back(*value);
        }
        return true;
    }
    const toml::array* list = node.as_array();
    if (list == nullptr)
    {
        return false;
    }
    for (const toml::node& item : *list)
    {
        const auto value = item.value<std::string>();
        if (!value)
        {
            return false;
        }
        if (!value->empty())
        {
            out.push_back(*value);
        }
    }
    return true;
}

bool ValidatePadBindings(std::string_view section, std::string_view action,
                         std::span<const std::string> specs, std::string& error)
{
    for (const std::string& spec : specs)
    {
        PadChord chord;
        if (!ParsePadChord(spec, chord))
        {
            error = "unknown gamepad binding \"" + spec + "\" in [" + std::string(section) + "] " +
                    std::string(action);
            return false;
        }
    }
    return true;
}

bool ParseBindingTable(const toml::table* table, std::string_view section,
                       std::array<std::vector<std::string>, kInputActionCount>& target,
                       bool validate_pad, std::string& error)
{
    if (table == nullptr)
    {
        return true;
    }
    for (const auto& [name, node] : *table)
    {
        const std::size_t index = FindActionIndex(name.str());
        if (index == kInputActionCount)
        {
            error = "unknown action [" + std::string(section) + "] " + std::string(name.str());
            return false;
        }
        if (!ReadStringList(node, target[index]))
        {
            error = "[" + std::string(section) + "] " + std::string(name.str()) +
                    " must be a string or list";
            return false;
        }
        if (validate_pad && !ValidatePadBindings(section, name.str(), target[index], error))
        {
            return false;
        }
    }
    return true;
}

bool ReadStickFloat(const toml::table& table, const InputSettingSpec& spec, float& dst,
                    std::string& error)
{
    const toml::node* node = table.get(spec.key);
    if (node == nullptr)
    {
        return true;
    }
    const auto raw = node->value<double>();
    if (!raw)
    {
        error = "[input] " + std::string(spec.key) + " must be a number";
        return false;
    }
    const auto value = static_cast<float>(*raw);
    if (value < spec.min_value || value > spec.max_value)
    {
        error = "[input] " + std::string(spec.key) + " is out of range";
        return false;
    }
    dst = value;
    return true;
}

bool ParseStickSettings(const toml::table* input, StickConfig& out, std::string& error)
{
    if (input == nullptr)
    {
        return true;
    }
    const std::array<float*, 4> fields = {&out.left_deadzone, &out.left_diagonal,
                                          &out.right_deadzone, &out.trigger_threshold};
    for (std::size_t i = 0; i < kInputSettingSpecs.size(); ++i)
    {
        if (!ReadStickFloat(*input, kInputSettingSpecs[i], *fields[i], error))
        {
            return false;
        }
    }
    return true;
}

void EvalLeftStick(const PadDeviceState& pad, const StickConfig& sticks,
                   std::array<bool, kPadTokenCount>& tokens)
{
    const float mag = std::hypot(pad.left_x, pad.left_y);
    if (mag < sticks.left_deadzone || mag <= 0.0F)
    {
        return;
    }
    const float nx = pad.left_x / mag;
    const float ny = pad.left_y / mag;
    const float ax = std::abs(nx);
    const float ay = std::abs(ny);
    bool horiz = ax >= sticks.left_diagonal;
    bool vert = ay >= sticks.left_diagonal;
    if (!horiz && !vert)
    {
        horiz = ax >= ay;
        vert = !horiz;
    }
    if (horiz)
    {
        tokens[static_cast<std::size_t>(nx < 0.0F ? PadToken::LeftStickLeft
                                                  : PadToken::LeftStickRight)] = true;
    }
    if (vert)
    {
        tokens[static_cast<std::size_t>(ny < 0.0F ? PadToken::LeftStickUp
                                                  : PadToken::LeftStickDown)] = true;
    }
}

void EvalRightStick(const PadDeviceState& pad, const StickConfig& sticks,
                    std::array<bool, kPadTokenCount>& tokens)
{
    const float mag = std::hypot(pad.right_x, pad.right_y);
    if (mag < sticks.right_deadzone || mag <= 0.0F)
    {
        return;
    }
    if (std::abs(pad.right_x) >= std::abs(pad.right_y))
    {
        tokens[static_cast<std::size_t>(pad.right_x < 0.0F ? PadToken::RightStickLeft
                                                           : PadToken::RightStickRight)] = true;
    }
    else
    {
        tokens[static_cast<std::size_t>(pad.right_y < 0.0F ? PadToken::RightStickUp
                                                           : PadToken::RightStickDown)] = true;
    }
}

std::array<bool, kPadTokenCount> EvaluatePadTokens(const PadDeviceState& pad,
                                                   const StickConfig& sticks)
{
    std::array<bool, kPadTokenCount> tokens = pad.buttons;
    EvalLeftStick(pad, sticks, tokens);
    EvalRightStick(pad, sticks, tokens);
    if (pad.left_trigger >= sticks.trigger_threshold)
    {
        tokens[static_cast<std::size_t>(PadToken::LeftTrigger)] = true;
    }
    if (pad.right_trigger >= sticks.trigger_threshold)
    {
        tokens[static_cast<std::size_t>(PadToken::RightTrigger)] = true;
    }
    return tokens;
}

bool ChordMatches(const PadChord& chord, const std::array<bool, kPadTokenCount>& flags,
                  bool require_all)
{
    if (chord.tokens.empty())
    {
        return false;
    }
    const auto is_set = [&](PadToken token) { return flags[static_cast<std::size_t>(token)]; };
    return require_all ? std::ranges::all_of(chord.tokens, is_set)
                       : std::ranges::any_of(chord.tokens, is_set);
}

void HideTokens(std::span<const PadToken> tokens, std::array<bool, kPadTokenCount>& hidden)
{
    for (const PadToken token : tokens)
    {
        hidden[static_cast<std::size_t>(token)] = true;
    }
}

bool ApplyShellChord(const PadChord& chord, const std::array<bool, kPadTokenCount>& tokens,
                     std::array<bool, kPadTokenCount>& hidden, bool multi_token)
{
    const bool is_multi = chord.tokens.size() >= 2U;
    if (is_multi != multi_token)
    {
        return false;
    }
    if (is_multi && chord.tokens[0] == PadToken::Guide &&
        tokens[static_cast<std::size_t>(PadToken::Guide)])
    {
        HideTokens(std::span<const PadToken>(chord.tokens).subspan(1), hidden);
    }
    if (!ChordMatches(chord, tokens, true))
    {
        return false;
    }
    if (!is_multi && ChordMatches(chord, hidden, false))
    {
        return false;
    }
    HideTokens(chord.tokens, hidden);
    return true;
}

void CollectShellAndHidden(const std::array<std::vector<PadChord>, kInputActionCount>& pad_chords,
                           const std::array<bool, kPadTokenCount>& tokens,
                           std::uint32_t& shell_active, std::array<bool, kPadTokenCount>& hidden)
{
    for (const bool multi_token : {true, false})
    {
        for (std::size_t i = kPadButtonCount; i < kInputActionCount; ++i)
        {
            for (const PadChord& chord : pad_chords[i])
            {
                if (ApplyShellChord(chord, tokens, hidden, multi_token))
                {
                    shell_active |= (1U << i);
                }
            }
        }
    }
    if ((shell_active & (1U << static_cast<std::size_t>(InputAction::Radial))) != 0U)
    {
        constexpr std::array<PadToken, 4> kRightStick = {
            PadToken::RightStickUp,
            PadToken::RightStickDown,
            PadToken::RightStickLeft,
            PadToken::RightStickRight,
        };
        HideTokens(kRightStick, hidden);
    }
}

std::uint16_t
EvalRawGameButtons(const std::array<std::vector<PadChord>, kInputActionCount>& pad_chords,
                   const std::array<bool, kPadTokenCount>& tokens,
                   const std::array<bool, kPadTokenCount>& hidden,
                   std::uint32_t keyboard_action_mask)
{
    auto raw_game = static_cast<std::uint16_t>(keyboard_action_mask & kLow16Mask);
    for (std::size_t i = 0; i < kPadButtonCount; ++i)
    {
        for (const PadChord& chord : pad_chords[i])
        {
            if (ChordMatches(chord, tokens, true) && !ChordMatches(chord, hidden, false))
            {
                raw_game = static_cast<std::uint16_t>(raw_game | (1U << i));
                break;
            }
        }
    }
    return raw_game;
}

std::uint16_t CancelOpposites(std::uint16_t pressed)
{
    constexpr std::uint16_t kUpDown = (1U << static_cast<std::size_t>(PadButton::Up)) |
                                      (1U << static_cast<std::size_t>(PadButton::Down));
    constexpr std::uint16_t kLeftRight = (1U << static_cast<std::size_t>(PadButton::Left)) |
                                         (1U << static_cast<std::size_t>(PadButton::Right));
    if ((pressed & kUpDown) == kUpDown)
    {
        pressed = static_cast<std::uint16_t>(pressed & ~kUpDown);
    }
    if ((pressed & kLeftRight) == kLeftRight)
    {
        pressed = static_cast<std::uint16_t>(pressed & ~kLeftRight);
    }
    return pressed;
}

std::string PadColumn(std::string_view value, std::size_t width)
{
    std::string out(value);
    if (out.size() < width)
    {
        out.append(width - out.size(), ' ');
    }
    return out;
}

bool ParseExact(std::string_view text, auto& value, int base)
{
    const char* begin = text.data();
    const char* end = begin + text.size();
    const auto [ptr, ec] = std::from_chars(begin, end, value, base);
    return ec == std::errc{} && ptr == end;
}

std::size_t EventLength(std::string_view text)
{
    if (!text.starts_with("image:") && !text.starts_with("display:"))
    {
        return 0;
    }
    const auto plus = text.rfind('+');
    return plus == std::string_view::npos ? text.size() : plus;
}

constexpr std::uint16_t kAllButtons = std::numeric_limits<std::uint16_t>::max();

using Words = std::span<const std::string>;

struct RouteParser
{
    InputScript& script;
    std::size_t line = 0;
    std::string error;

    bool Fail(std::string message)
    {
        error = std::move(message);
        return false;
    }

    bool Add(RouteStatement statement)
    {
        statement.line = line;
        statement.step = script.steps.size() - 1;
        script.statements.push_back(statement);
        return true;
    }

    bool Buttons(Words& words, std::uint16_t& mask)
    {
        mask = 0;
        while (!words.empty())
        {
            const std::string_view word = words.front();
            std::uint16_t bit = word == "all" ? kAllButtons : std::uint16_t{0};
            for (std::size_t i = 0; i < kPadButtonCount && bit == 0; ++i)
            {
                const auto button = static_cast<PadButton>(i);
                bit = PadButtonName(button) == word
                          ? psx::PadBit::FromPsyqMask(static_cast<std::uint16_t>(1U << i))
                          : std::uint16_t{0};
            }
            if (bit == 0)
            {
                break;
            }
            mask = static_cast<std::uint16_t>(mask | bit);
            words = words.subspan(1);
        }
        return mask != 0 || Fail("expected a button name");
    }

    bool Number(Words& words, std::int64_t& value)
    {
        if (words.empty() || !ParseExact(words.front(), value, kDecimalBase) || value < 0)
        {
            return Fail("expected a number");
        }
        words = words.subspan(1);
        return true;
    }

    static bool Keyword(Words& words, std::string_view keyword)
    {
        if (words.empty() || words.front() != keyword)
        {
            return false;
        }
        words = words.subspan(1);
        return true;
    }

    bool Event(Words& words, RouteStatement& out)
    {
        const bool image = Keyword(words, "image");
        if (!image && !Keyword(words, "display"))
        {
            return Fail("expected image or display");
        }
        if (words.empty())
        {
            return Fail("expected an event name");
        }
        script.events.push_back((image ? "image:" : "display:") + words.front());
        out.event = script.events.size();
        words = words.subspan(1);
        return true;
    }

    bool Timeout(Words& words, RouteStatement& out)
    {
        return !Keyword(words, "timeout") || Number(words, out.timeout);
    }

    bool End(Words words) { return words.empty() || Fail("unexpected \"" + words.front() + "\""); }

    bool ParseWait(Words words)
    {
        RouteStatement s{.op = RouteOp::WaitEvent};
        Keyword(words, "until");
        if (Keyword(words, "vblanks"))
        {
            s.op = RouteOp::WaitVBlanks;
            return Number(words, s.amount) && End(words) && Add(s);
        }
        return Event(words, s) && Timeout(words, s) && End(words) && Add(s);
    }

    bool ParsePress(Words words)
    {
        RouteStatement s{.op = RouteOp::Press};
        if (!Buttons(words, s.mask))
        {
            return false;
        }
        if (words.empty())
        {
            return Add(s);
        }
        s.op = RouteOp::Every;
        if (!Keyword(words, "every") || !Number(words, s.period) || s.period < kTapVBlanks)
        {
            return Fail("expected \"every\" with a period of at least 8");
        }
        if (Keyword(words, "for"))
        {
            return Number(words, s.amount) && End(words) && Add(s);
        }
        if (!Keyword(words, "until"))
        {
            return Fail(R"(expected "for N" or "until image NAME")");
        }
        return Event(words, s) && Timeout(words, s) && End(words) && Add(s);
    }

    bool ParseRelease(Words words)
    {
        RouteStatement s{.op = RouteOp::Release};
        return Buttons(words, s.mask) && End(words) && Add(s);
    }

    bool ParseHold(Words words)
    {
        RouteStatement s{.op = RouteOp::Hold};
        return Buttons(words, s.mask) && (Keyword(words, "for") || Fail("expected \"for\"")) &&
               Number(words, s.amount) && End(words) && Add(s);
    }

    bool ParseTap(Words words)
    {
        RouteStatement s{.op = RouteOp::Hold, .amount = kTapVBlanks};
        return Buttons(words, s.mask) && End(words) && Add(s);
    }

    bool ParseWalk(Words words)
    {
        RouteStatement s{.op = RouteOp::Walk};
        if (!Buttons(words, s.mask))
        {
            return false;
        }
        if (Keyword(words, "for"))
        {
            return Number(words, s.amount) && End(words) && Add(s);
        }
        if (!Keyword(words, "until"))
        {
            return Fail(R"(expected "for N" or "until image NAME")");
        }
        return Event(words, s) && Timeout(words, s) && End(words) && Add(s);
    }

    bool ParseStep(Words words)
    {
        std::string name;
        for (const std::string& word : words)
        {
            name += (name.empty() ? "" : " ") + word;
        }
        std::erase(name, '"');
        script.steps.push_back(name);
        return !name.empty() || Fail("expected a step name");
    }

    bool ParseAt(Words words);
};

struct RouteVerb
{
    std::string_view word;
    bool (RouteParser::*parse)(Words);
};

constexpr std::array<RouteVerb, 8> kRouteVerbs = {{
    {"at", &RouteParser::ParseAt},
    {"wait", &RouteParser::ParseWait},
    {"press", &RouteParser::ParsePress},
    {"release", &RouteParser::ParseRelease},
    {"hold", &RouteParser::ParseHold},
    {"tap", &RouteParser::ParseTap},
    {"walk", &RouteParser::ParseWalk},
    {"step", &RouteParser::ParseStep},
}};

bool RouteParser::ParseAt(Words words)
{
    RouteStatement wait{.op = RouteOp::WaitAt};
    if (!Number(words, wait.amount))
    {
        return false;
    }
    Add(wait);
    for (const RouteVerb& verb : kRouteVerbs)
    {
        if (!words.empty() && words.front() == verb.word && verb.word != "at")
        {
            return (this->*verb.parse)(words.subspan(1));
        }
    }
    return Fail("expected a statement after the time");
}

}

InputRouter::InputRouter()
{
    Configure(DefaultKeybindings());
}

void InputRouter::Configure(const Keybindings& bindings)
{
    m_sticks = bindings.sticks;
    CompileChords(
        bindings.pad, PadToken::None, ParsePadToken, [](const std::string&) {}, m_pad_chords);
}

void InputRouter::SetLayer(InputLayer layer)
{
    if (m_layer == InputLayer::Overlay && layer == InputLayer::Game)
    {
        m_suppressed_game_bits = m_last_raw_game_bits;
    }
    m_layer = layer;
}

void InputRouter::SuppressCurrentHeld(std::uint32_t keyboard_action_mask, const PadDeviceState& pad)
{
    const auto tokens = EvaluatePadTokens(pad, m_sticks);
    std::uint32_t shell_active = keyboard_action_mask & ~((1U << kPadButtonCount) - 1U);
    std::array<bool, kPadTokenCount> hidden{};
    CollectShellAndHidden(m_pad_chords, tokens, shell_active, hidden);
    const std::uint16_t raw_game =
        EvalRawGameButtons(m_pad_chords, tokens, hidden, keyboard_action_mask);
    m_suppressed_game_bits = static_cast<std::uint16_t>(m_suppressed_game_bits | raw_game);
    m_prev_shell |= shell_active;
}

RouterOutput InputRouter::Update(std::uint32_t keyboard_action_mask, const PadDeviceState& pad)
{
    const auto tokens = EvaluatePadTokens(pad, m_sticks);
    std::uint32_t shell_active = keyboard_action_mask & ~((1U << kPadButtonCount) - 1U);
    std::array<bool, kPadTokenCount> hidden{};
    CollectShellAndHidden(m_pad_chords, tokens, shell_active, hidden);

    std::uint16_t raw_game = EvalRawGameButtons(m_pad_chords, tokens, hidden, keyboard_action_mask);
    raw_game = CancelOpposites(raw_game);
    m_last_raw_game_bits = raw_game;

    const std::uint32_t shell_triggers = shell_active & ~m_prev_shell;
    m_prev_shell = shell_active;
    const bool radial_held =
        (shell_active & (1U << static_cast<std::size_t>(InputAction::Radial))) != 0U;

    if (m_layer == InputLayer::Overlay)
    {
        return RouterOutput{
            .game_pad = 0,
            .overlay_actions = static_cast<std::uint32_t>(raw_game) | shell_active,
            .shell_active = shell_active,
            .shell_triggers = shell_triggers,
            .radial_held = radial_held,
        };
    }

    m_suppressed_game_bits = static_cast<std::uint16_t>(m_suppressed_game_bits & raw_game);
    const auto effective = static_cast<std::uint16_t>(raw_game & ~m_suppressed_game_bits);
    const std::uint16_t ps1_pad = psx::PadBit::FromPsyqMask(effective);
    return RouterOutput{
        .game_pad = ps1_pad,
        .overlay_actions = 0,
        .shell_active = shell_active,
        .shell_triggers = shell_triggers,
        .radial_held = radial_held,
    };
}

std::span<const ActionSpec> ActionRegistry()
{
    return kActionSpecs;
}

std::span<const PadChipSpec> PadInputChips()
{
    return kPadInputChips;
}

std::span<const InputSettingSpec> InputSettingsRegistry()
{
    return kInputSettingSpecs;
}

Keybindings DefaultKeybindings()
{
    Keybindings out;
    for (const ActionSpec& spec : kActionSpecs)
    {
        const auto idx = static_cast<std::size_t>(spec.action);
        out.keys[idx] = SplitCsvOwned(spec.default_keys);
        out.pad[idx] = SplitCsvOwned(spec.default_pad);
    }
    return out;
}

std::string_view PadButtonName(PadButton button)
{
    return InputActionName(static_cast<InputAction>(button));
}

std::string_view InputActionName(InputAction action)
{
    for (const ActionSpec& spec : kActionSpecs)
    {
        if (spec.action == action)
        {
            return spec.name;
        }
    }
    return {};
}

PadToken ParsePadToken(std::string_view name)
{
    const std::string lower = core::LowerAscii(core::TrimAscii(name));
    for (const TokenEntry& entry : kPadTokens)
    {
        if (entry.name == lower)
        {
            return entry.token;
        }
    }
    return PadToken::None;
}

std::string_view PadTokenName(PadToken token)
{
    for (const TokenEntry& entry : kPadTokens)
    {
        if (entry.token == token)
        {
            return entry.name;
        }
    }
    return {};
}

bool ParsePadChord(std::string_view spec, PadChord& out)
{
    return ParseChord(spec, PadToken::None, ParsePadToken, out);
}

std::string FormatControlsMarkdown()
{
    std::size_t w0 = std::string_view("action").size();
    std::size_t w1 = std::string_view("keyboard").size();
    std::size_t w2 = std::string_view("gamepad").size();
    for (const ActionSpec& spec : kActionSpecs)
    {
        const std::string_view keys = spec.default_keys.empty() ? "(none)" : spec.default_keys;
        const std::string_view pad = spec.default_pad.empty() ? "(none)" : spec.default_pad;
        w0 = std::max(w0, spec.name.size());
        w1 = std::max(w1, keys.size());
        w2 = std::max(w2, pad.size());
    }
    std::string out;
    out += "| " + PadColumn("action", w0) + " | " + PadColumn("keyboard", w1) + " | " +
           PadColumn("gamepad", w2) + " |\n";
    out += "| " + std::string(w0, '-') + " | " + std::string(w1, '-') + " | " +
           std::string(w2, '-') + " |\n";
    for (const ActionSpec& spec : kActionSpecs)
    {
        const std::string_view keys = spec.default_keys.empty() ? "(none)" : spec.default_keys;
        const std::string_view pad = spec.default_pad.empty() ? "(none)" : spec.default_pad;
        out += "| " + PadColumn(spec.name, w0) + " | " + PadColumn(keys, w1) + " | " +
               PadColumn(pad, w2) + " |\n";
    }
    return out;
}

bool ParseKeybindings(std::string_view toml_text, Keybindings& out, std::string& error)
{
    toml::parse_result parsed = toml::parse(toml_text);
    if (!parsed)
    {
        error = std::string(parsed.error().description());
        return false;
    }
    out = DefaultKeybindings();
    const toml::table* input = parsed["input"].as_table();
    if (!ParseStickSettings(input, out.sticks, error))
    {
        return false;
    }
    if (!ParseBindingTable(parsed["input"]["keys"].as_table(), "input.keys", out.keys, false,
                           error))
    {
        return false;
    }
    return ParseBindingTable(parsed["input"]["pad"].as_table(), "input.pad", out.pad, true, error);
}

bool LoadKeybindingsFile(const std::filesystem::path& file, Keybindings& out, std::string& error)
{
    std::error_code ec;
    if (file.empty() || !std::filesystem::exists(file, ec))
    {
        out = DefaultKeybindings();
        return true;
    }
    const auto bytes = core::ReadFileBytes(file);
    if (!bytes)
    {
        error = "cannot read the file";
        return false;
    }
    const std::string text(bytes->begin(), bytes->end());
    return ParseKeybindings(text, out, error);
}

namespace
{
void WriteBindingList(toml::table& dst, std::string_view key, const std::vector<std::string>& list)
{
    if (list.size() == 1U)
    {
        dst.insert_or_assign(key, list[0]);
        return;
    }
    toml::array arr;
    for (const std::string& item : list)
    {
        arr.push_back(item);
    }
    dst.insert_or_assign(key, std::move(arr));
}
}

bool SaveKeybindingsFile(const std::filesystem::path& file, const Keybindings& bindings)
{
    if (file.empty())
    {
        return false;
    }
    toml::table input;
    input.insert_or_assign("left_deadzone", static_cast<double>(bindings.sticks.left_deadzone));
    input.insert_or_assign("left_diagonal", static_cast<double>(bindings.sticks.left_diagonal));
    input.insert_or_assign("right_deadzone", static_cast<double>(bindings.sticks.right_deadzone));
    input.insert_or_assign("trigger_threshold",
                           static_cast<double>(bindings.sticks.trigger_threshold));

    toml::table keys_tbl;
    toml::table pad_tbl;
    for (const ActionSpec& spec : kActionSpecs)
    {
        const auto idx = static_cast<std::size_t>(spec.action);
        WriteBindingList(keys_tbl, spec.name, bindings.keys[idx]);
        WriteBindingList(pad_tbl, spec.name, bindings.pad[idx]);
    }
    input.insert_or_assign("keys", std::move(keys_tbl));
    input.insert_or_assign("pad", std::move(pad_tbl));

    std::ostringstream out;
    out << input << '\n';
    return UpdateConfigSection(file, "input", out.str());
}

bool ParseInputScript(std::string_view text, InputScript& out, std::string& error)
{
    out = InputScript{};
    RouteParser parser{.script = out, .line = 0, .error = {}};
    std::istringstream lines{std::string(text)};
    std::string raw;
    while (std::getline(lines, raw))
    {
        ++parser.line;
        raw.resize(std::min(raw.find('#'), raw.size()));
        std::istringstream tokens(raw);
        std::vector<std::string> words{std::istream_iterator<std::string>(tokens),
                                       std::istream_iterator<std::string>()};
        if (words.empty())
        {
            continue;
        }
        const auto* const verb = std::ranges::find(kRouteVerbs, words.front(), &RouteVerb::word);
        const bool ok = verb != kRouteVerbs.end()
                            ? (parser.*verb->parse)(Words(words).subspan(1))
                            : parser.Fail("unknown statement \"" + words.front() + "\"");
        if (!ok)
        {
            error = "line " + std::to_string(parser.line) + ": " + parser.error;
            return false;
        }
    }
    return true;
}

bool ParseVBlankAnchor(std::string_view text, VBlankAnchor& out)
{
    const std::size_t event = EventLength(text);
    out = VBlankAnchor{.event = std::string(text.substr(0, event))};
    if (event == text.size())
    {
        return event > 0;
    }
    return ParseExact(text.substr(event == 0 ? 0 : event + 1), out.offset, kDecimalBase);
}

namespace
{
struct RouteCursor
{
    std::uint16_t held = 0;
    std::int64_t now = 0;
    std::optional<std::uint16_t> result;
};

void FailRoute(const InputScript& script, const RouteStatement& s, std::string_view what)
{
    if (!script.failed)
    {
        script.failed = true;
        core::Log::Error("input", R"(route failed at line {} (step "{}"): {})", s.line,
                         script.steps[s.step], what);
    }
}

std::uint16_t WithMask(const RouteCursor& cursor, const RouteStatement& s)
{
    return static_cast<std::uint16_t>(cursor.held | s.mask);
}

void StepHold(RouteCursor& cursor, const RouteStatement& s, std::int64_t vblank)
{
    if (vblank < cursor.now + s.amount)
    {
        cursor.result = WithMask(cursor, s);
        return;
    }
    cursor.now += s.amount;
}

void StepWaitEvent(const InputScript& script, RouteCursor& cursor, const RouteStatement& s,
                   std::int64_t vblank, std::optional<std::int64_t> at)
{
    const std::int64_t limit = cursor.now + s.timeout;
    const bool expired = s.timeout > 0 && vblank > limit;
    if (!at && !expired)
    {
        cursor.result = cursor.held;
        return;
    }
    if (!at || (s.timeout > 0 && *at > limit))
    {
        FailRoute(script, s, std::format("the event did not happen within {} VBlanks", s.timeout));
        cursor.result = cursor.held;
        return;
    }
    cursor.now = std::max(cursor.now, *at);
}

void StepEveryFor(RouteCursor& cursor, const RouteStatement& s, std::int64_t vblank)
{
    const std::int64_t taps =
        s.amount < kTapVBlanks ? 0 : ((s.amount - kTapVBlanks) / s.period) + 1;
    const std::int64_t k = std::min(taps - 1, (vblank - cursor.now) / s.period);
    if (k >= 0 && vblank < cursor.now + k * s.period + kTapVBlanks)
    {
        cursor.result = WithMask(cursor, s);
        return;
    }
    cursor.now += s.amount;
}

void StepEveryUntil(const InputScript& script, RouteCursor& cursor, const RouteStatement& s,
                    std::int64_t vblank, std::optional<std::int64_t> at)
{
    for (std::int64_t tick = cursor.now; tick <= vblank; tick += s.period)
    {
        if (at && *at <= tick)
        {
            cursor.now = tick;
            return;
        }
        if (s.timeout > 0 && tick - cursor.now >= s.timeout)
        {
            FailRoute(script, s,
                      std::format("the event did not happen within {} VBlanks", s.timeout));
            break;
        }
        if (vblank < tick + kTapVBlanks)
        {
            cursor.result = WithMask(cursor, s);
            return;
        }
    }
    cursor.result = cursor.held;
}

constexpr std::array<std::uint16_t, 8> kWalkCompassMasks = {
    psx::PadBit::kUp,    static_cast<std::uint16_t>(psx::PadBit::kUp | psx::PadBit::kRight),
    psx::PadBit::kRight, static_cast<std::uint16_t>(psx::PadBit::kDown | psx::PadBit::kRight),
    psx::PadBit::kDown,  static_cast<std::uint16_t>(psx::PadBit::kDown | psx::PadBit::kLeft),
    psx::PadBit::kLeft,  static_cast<std::uint16_t>(psx::PadBit::kUp | psx::PadBit::kLeft),
};
constexpr std::uint16_t kWalkDirBits = static_cast<std::uint16_t>(
    psx::PadBit::kUp | psx::PadBit::kRight | psx::PadBit::kDown | psx::PadBit::kLeft);
constexpr std::array<int, 5> kWalkProbeOffsets = {0, 1, -1, 2, -2};
constexpr std::int64_t kWalkCheckInterval = 24;
constexpr std::int64_t kWalkNudgeVBlanks = 28;
constexpr std::int32_t kWalkMinMoveFixed = 0x2000;

std::uint16_t ResolveWalkMask(const InputScript& script, const RouteStatement& s,
                              std::int64_t vblank, PartyPosFn party_pos)
{
    const auto base_dir = static_cast<std::uint16_t>(s.mask & kWalkDirBits);
    const auto extra = static_cast<std::uint16_t>(s.mask & ~kWalkDirBits);
    const auto* const it = std::ranges::find(kWalkCompassMasks, base_dir);
    if (it == kWalkCompassMasks.end() || party_pos == nullptr)
    {
        return s.mask;
    }
    const int base_idx = static_cast<int>(it - kWalkCompassMasks.begin());
    WalkNavState& nav = script.walk;
    std::int32_t x = 0;
    std::int32_t y = 0;
    if (party_pos(x, y))
    {
        if (nav.active_line != s.line || nav.last_check_vblank < 0 ||
            vblank < nav.last_check_vblank)
        {
            nav = WalkNavState{.active_line = s.line,
                               .last_check_vblank = vblank,
                               .nudge_until_vblank = -1,
                               .last_x = x,
                               .last_y = y,
                               .probe_index = 0};
        }
        else if (vblank - nav.last_check_vblank >= kWalkCheckInterval)
        {
            const std::int64_t dx =
                std::abs(static_cast<std::int64_t>(x) - static_cast<std::int64_t>(nav.last_x));
            const std::int64_t dy =
                std::abs(static_cast<std::int64_t>(y) - static_cast<std::int64_t>(nav.last_y));
            if (dx + dy < kWalkMinMoveFixed)
            {
                const int probe_count = static_cast<int>(kWalkProbeOffsets.size()) - 1;
                nav.probe_index = (nav.probe_index % probe_count) + 1;
                nav.nudge_until_vblank = vblank + kWalkNudgeVBlanks;
            }
            else if (nav.probe_index != 0 && vblank >= nav.nudge_until_vblank)
            {
                nav.probe_index = 0;
            }
            nav.last_x = x;
            nav.last_y = y;
            nav.last_check_vblank = vblank;
        }
    }
    const int dir_count = static_cast<int>(kWalkCompassMasks.size());
    const int offset = kWalkProbeOffsets[static_cast<std::size_t>(nav.probe_index)];
    const int idx = ((base_idx + offset) % dir_count + dir_count) % dir_count;
    return static_cast<std::uint16_t>(kWalkCompassMasks[static_cast<std::size_t>(idx)] | extra);
}

void StepWalk(const InputScript& script, RouteCursor& cursor, const RouteStatement& s,
              std::int64_t vblank, std::optional<std::int64_t> at, PartyPosFn party_pos)
{
    if (s.event == 0)
    {
        if (vblank < cursor.now + s.amount)
        {
            cursor.result = static_cast<std::uint16_t>(
                cursor.held | ResolveWalkMask(script, s, vblank, party_pos));
            return;
        }
        cursor.now += s.amount;
        return;
    }
    if (at && *at <= vblank)
    {
        cursor.now = std::max(cursor.now, *at);
        return;
    }
    if (s.timeout > 0 && vblank - cursor.now >= s.timeout)
    {
        FailRoute(script, s, std::format("the event did not happen within {} VBlanks", s.timeout));
        cursor.result = cursor.held;
        return;
    }
    cursor.result =
        static_cast<std::uint16_t>(cursor.held | ResolveWalkMask(script, s, vblank, party_pos));
}

void Step(const InputScript& script, RouteCursor& cursor, const RouteStatement& s,
          std::int64_t vblank, EventVBlankFn event_vblank, PartyPosFn party_pos)
{
    std::optional<std::int64_t> at;
    if (s.event != 0)
    {
        at = event_vblank(script.events[s.event - 1]);
    }
    switch (s.op)
    {
    case RouteOp::Press:
        cursor.held = static_cast<std::uint16_t>(cursor.held | s.mask);
        break;
    case RouteOp::Release:
        cursor.held = static_cast<std::uint16_t>(cursor.held & ~s.mask);
        break;
    case RouteOp::Hold:
        StepHold(cursor, s, vblank);
        break;
    case RouteOp::WaitVBlanks:
        cursor.now += s.amount;
        break;
    case RouteOp::WaitAt:
        cursor.now = s.amount;
        break;
    case RouteOp::WaitEvent:
        StepWaitEvent(script, cursor, s, vblank, at);
        break;
    case RouteOp::Every:
        if (s.event == 0)
        {
            StepEveryFor(cursor, s, vblank);
        }
        else
        {
            StepEveryUntil(script, cursor, s, vblank, at);
        }
        break;
    case RouteOp::Walk:
        StepWalk(script, cursor, s, vblank, at, party_pos);
        break;
    }
}
}

std::uint16_t SampleInputScript(const InputScript& script, std::int64_t vblank,
                                EventVBlankFn event_vblank, PartyPosFn party_pos)
{
    RouteCursor cursor;
    for (const RouteStatement& s : script.statements)
    {
        if (cursor.now > vblank)
        {
            break;
        }
        Step(script, cursor, s, vblank, event_vblank, party_pos);
        if (cursor.result)
        {
            return *cursor.result;
        }
    }
    return cursor.held;
}

}
