#include "core/keybindings.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#define TOML_EXCEPTIONS 0
#include <toml++/toml.hpp>

namespace bof3 {
namespace {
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
    {InputAction::Select, "select", "Backspace", "back", "bof3 / SDL", true},
    {InputAction::Menu, "menu", "Escape", "guide, left_stick+right_stick", "RetroArch / Steam",
     false},
    {InputAction::Help, "help", "F1", "guide+start", "Desktop / RetroArch", false},
    {InputAction::Radial, "radial", "", "right_stick", "Controller quick menu", false},
}};

constexpr std::array<InputSettingSpec, 4> kInputSettingSpecs = {{
    {"left_deadzone", SettingClass::Comfort, 0.25F, 0.0F, 0.95F,
     "Left stick dead zone before a direction engages"},
    {"left_diagonal", SettingClass::Comfort, 0.35F, 0.0F, 0.95F,
     "Left stick off-axis threshold for diagonal directions"},
    {"right_deadzone", SettingClass::Comfort, 0.35F, 0.0F, 0.95F,
     "Right stick dead zone for L1/R1 camera turn"},
    {"trigger_threshold", SettingClass::Comfort, 0.25F, 0.05F, 0.95F,
     "Analog trigger threshold for L2/R2"},
}};

struct TokenEntry {
    std::string_view name;
    PadToken token;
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

std::string LowerAscii(std::string_view text) {
    std::string out(text);
    for (char& ch : out) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return out;
}

std::string_view TrimAscii(std::string_view text) {
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front())) != 0) {
        text.remove_prefix(1);
    }
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back())) != 0) {
        text.remove_suffix(1);
    }
    return text;
}

std::vector<std::string> SplitCsv(std::string_view text) {
    std::vector<std::string> out;
    while (!text.empty()) {
        const auto comma = text.find(',');
        const std::string_view part = TrimAscii(text.substr(0, comma));
        if (!part.empty()) {
            out.emplace_back(part);
        }
        if (comma == std::string_view::npos) {
            break;
        }
        text.remove_prefix(comma + 1);
    }
    return out;
}

std::size_t FindActionIndex(std::string_view name) {
    for (const ActionSpec& spec : kActionSpecs) {
        if (spec.name == name) {
            return static_cast<std::size_t>(spec.action);
        }
    }
    return kInputActionCount;
}

bool ReadStringList(const toml::node& node, std::vector<std::string>& out) {
    out.clear();
    if (const auto value = node.value<std::string>()) {
        if (!value->empty()) {
            out.push_back(*value);
        }
        return true;
    }
    const toml::array* list = node.as_array();
    if (list == nullptr) {
        return false;
    }
    for (const toml::node& item : *list) {
        const auto value = item.value<std::string>();
        if (!value) {
            return false;
        }
        if (!value->empty()) {
            out.push_back(*value);
        }
    }
    return true;
}

bool ParseBindingTable(const toml::table* table, std::string_view section,
                       std::array<std::vector<std::string>, kInputActionCount>& target,
                       bool validate_pad, std::string& error) {
    if (table == nullptr) {
        return true;
    }
    for (const auto& [name, node] : *table) {
        const std::size_t index = FindActionIndex(name.str());
        if (index == kInputActionCount) {
            error = "unknown action [" + std::string(section) + "] " + std::string(name.str());
            return false;
        }
        if (!ReadStringList(node, target[index])) {
            error = "[" + std::string(section) + "] " + std::string(name.str()) +
                    " must be a string or list";
            return false;
        }
        if (validate_pad) {
            for (const std::string& spec : target[index]) {
                PadChord chord;
                if (!ParsePadChord(spec, chord)) {
                    error = "unknown gamepad binding \"" + spec + "\" in [" + std::string(section) +
                            "] " + std::string(name.str());
                    return false;
                }
            }
        }
    }
    return true;
}

bool ReadStickFloat(const toml::table& table, const InputSettingSpec& spec, float& dst,
                    std::string& error) {
    const toml::node* node = table.get(spec.key);
    if (node == nullptr) {
        return true;
    }
    const auto raw = node->value<double>();
    if (!raw) {
        error = "[input] " + std::string(spec.key) + " must be a number";
        return false;
    }
    const auto value = static_cast<float>(*raw);
    if (value < spec.min_value || value > spec.max_value) {
        error = "[input] " + std::string(spec.key) + " is out of range";
        return false;
    }
    dst = value;
    return true;
}

bool ParseStickSettings(const toml::table* input, StickConfig& out, std::string& error) {
    if (input == nullptr) {
        return true;
    }
    const std::array<float*, 4> fields = {&out.left_deadzone, &out.left_diagonal,
                                          &out.right_deadzone, &out.trigger_threshold};
    for (std::size_t i = 0; i < kInputSettingSpecs.size(); ++i) {
        if (!ReadStickFloat(*input, kInputSettingSpecs[i], *fields[i], error)) {
            return false;
        }
    }
    return true;
}

void EvalLeftStick(const PadDeviceState& pad, const StickConfig& sticks,
                   std::array<bool, kPadTokenCount>& tokens) {
    const float mag = std::hypot(pad.left_x, pad.left_y);
    if (mag < sticks.left_deadzone || mag <= 0.0F) {
        return;
    }
    const float nx = pad.left_x / mag;
    const float ny = pad.left_y / mag;
    const float ax = std::abs(nx);
    const float ay = std::abs(ny);
    bool horiz = ax >= sticks.left_diagonal;
    bool vert = ay >= sticks.left_diagonal;
    if (!horiz && !vert) {
        horiz = ax >= ay;
        vert = !horiz;
    }
    if (horiz) {
        tokens[static_cast<std::size_t>(nx < 0.0F ? PadToken::LeftStickLeft
                                                  : PadToken::LeftStickRight)] = true;
    }
    if (vert) {
        tokens[static_cast<std::size_t>(ny < 0.0F ? PadToken::LeftStickUp
                                                  : PadToken::LeftStickDown)] = true;
    }
}

void EvalRightStick(const PadDeviceState& pad, const StickConfig& sticks,
                    std::array<bool, kPadTokenCount>& tokens) {
    const float mag = std::hypot(pad.right_x, pad.right_y);
    if (mag < sticks.right_deadzone || mag <= 0.0F) {
        return;
    }
    if (std::abs(pad.right_x) >= std::abs(pad.right_y)) {
        tokens[static_cast<std::size_t>(pad.right_x < 0.0F ? PadToken::RightStickLeft
                                                           : PadToken::RightStickRight)] = true;
    } else {
        tokens[static_cast<std::size_t>(pad.right_y < 0.0F ? PadToken::RightStickUp
                                                           : PadToken::RightStickDown)] = true;
    }
}

std::array<bool, kPadTokenCount> EvaluatePadTokens(const PadDeviceState& pad,
                                                   const StickConfig& sticks) {
    std::array<bool, kPadTokenCount> tokens = pad.buttons;
    EvalLeftStick(pad, sticks, tokens);
    EvalRightStick(pad, sticks, tokens);
    if (pad.left_trigger >= sticks.trigger_threshold) {
        tokens[static_cast<std::size_t>(PadToken::LeftTrigger)] = true;
    }
    if (pad.right_trigger >= sticks.trigger_threshold) {
        tokens[static_cast<std::size_t>(PadToken::RightTrigger)] = true;
    }
    return tokens;
}

bool ChordActive(const PadChord& chord, const std::array<bool, kPadTokenCount>& tokens) {
    if (chord.tokens.empty()) {
        return false;
    }
    return std::ranges::all_of(
        chord.tokens, [&](PadToken token) { return tokens[static_cast<std::size_t>(token)]; });
}

bool ChordHidden(const PadChord& chord, const std::array<bool, kPadTokenCount>& hidden) {
    return std::ranges::any_of(
        chord.tokens, [&](PadToken token) { return hidden[static_cast<std::size_t>(token)]; });
}

void HideTokens(std::span<const PadToken> tokens, std::array<bool, kPadTokenCount>& hidden) {
    for (const PadToken token : tokens) {
        hidden[static_cast<std::size_t>(token)] = true;
    }
}

bool ApplyShellChord(const PadChord& chord, const std::array<bool, kPadTokenCount>& tokens,
                     std::array<bool, kPadTokenCount>& hidden) {
    if (chord.tokens.size() >= 2 && chord.tokens[0] == PadToken::Guide &&
        tokens[static_cast<std::size_t>(PadToken::Guide)]) {
        HideTokens(std::span<const PadToken>(chord.tokens).subspan(1), hidden);
    }
    if (!ChordActive(chord, tokens)) {
        return false;
    }
    if (chord.tokens.size() >= 2) {
        HideTokens(chord.tokens, hidden);
    }
    return true;
}

void CollectShellAndHidden(const std::array<std::vector<PadChord>, kInputActionCount>& pad_chords,
                           const std::array<bool, kPadTokenCount>& tokens,
                           std::uint32_t& shell_active, std::array<bool, kPadTokenCount>& hidden) {
    for (std::size_t i = kPadButtonCount; i < kInputActionCount; ++i) {
        for (const PadChord& chord : pad_chords[i]) {
            if (ApplyShellChord(chord, tokens, hidden)) {
                shell_active |= (1U << i);
            }
        }
    }
    if ((shell_active & (1U << static_cast<std::size_t>(InputAction::Radial))) != 0U) {
        constexpr std::array<PadToken, 4> kRightStick = {
            PadToken::RightStickUp,
            PadToken::RightStickDown,
            PadToken::RightStickLeft,
            PadToken::RightStickRight,
        };
        HideTokens(kRightStick, hidden);
    }
}

std::uint16_t CancelOpposites(std::uint16_t pressed) {
    constexpr std::uint16_t kUpDown = (1U << static_cast<std::size_t>(PadButton::Up)) |
                                      (1U << static_cast<std::size_t>(PadButton::Down));
    constexpr std::uint16_t kLeftRight = (1U << static_cast<std::size_t>(PadButton::Left)) |
                                         (1U << static_cast<std::size_t>(PadButton::Right));
    if ((pressed & kUpDown) == kUpDown) {
        pressed = static_cast<std::uint16_t>(pressed & ~kUpDown);
    }
    if ((pressed & kLeftRight) == kLeftRight) {
        pressed = static_cast<std::uint16_t>(pressed & ~kLeftRight);
    }
    return pressed;
}

std::string PadColumn(std::string_view value, std::size_t width) {
    std::string out(value);
    if (out.size() < width) {
        out.append(width - out.size(), ' ');
    }
    return out;
}

bool ParseClockDirective(std::string_view comment, RouteClock& clock) {
    const std::string lower = LowerAscii(TrimAscii(comment));
    constexpr std::string_view kPrefix = "clock:";
    if (!lower.starts_with(kPrefix)) {
        return false;
    }
    const std::string_view value = TrimAscii(std::string_view(lower).substr(kPrefix.size()));
    if (value == "frames") {
        clock = RouteClock::Frames;
        return true;
    }
    if (value == "vsync" || value == "vsyncs") {
        clock = RouteClock::VSync;
        return true;
    }
    return false;
}

}

InputRouter::InputRouter() {
    Configure(DefaultKeybindings());
}

void InputRouter::Configure(const Keybindings& bindings) {
    sticks_ = bindings.sticks;
    for (std::size_t i = 0; i < kInputActionCount; ++i) {
        pad_chords_[i].clear();
        for (const std::string& spec : bindings.pad[i]) {
            PadChord chord;
            if (ParsePadChord(spec, chord)) {
                pad_chords_[i].push_back(std::move(chord));
            }
        }
    }
}

void InputRouter::SetLayer(InputLayer layer) {
    if (layer_ == InputLayer::Overlay && layer == InputLayer::Game) {
        suppressed_game_bits_ = last_raw_game_bits_;
    }
    layer_ = layer;
}

RouterOutput InputRouter::Update(std::uint32_t keyboard_action_mask, const PadDeviceState& pad) {
    const auto tokens = EvaluatePadTokens(pad, sticks_);
    std::uint32_t shell_active = keyboard_action_mask & ~((1U << kPadButtonCount) - 1U);
    std::array<bool, kPadTokenCount> hidden{};
    CollectShellAndHidden(pad_chords_, tokens, shell_active, hidden);

    auto raw_game = static_cast<std::uint16_t>(keyboard_action_mask & 0xFFFFU);
    for (std::size_t i = 0; i < kPadButtonCount; ++i) {
        for (const PadChord& chord : pad_chords_[i]) {
            if (ChordActive(chord, tokens) && !ChordHidden(chord, hidden)) {
                raw_game = static_cast<std::uint16_t>(raw_game | (1U << i));
                break;
            }
        }
    }
    raw_game = CancelOpposites(raw_game);
    last_raw_game_bits_ = raw_game;

    const std::uint32_t shell_triggers = shell_active & ~prev_shell_;
    prev_shell_ = shell_active;
    const bool radial_held =
        (shell_active & (1U << static_cast<std::size_t>(InputAction::Radial))) != 0U;

    if (layer_ == InputLayer::Overlay) {
        return RouterOutput{
            .game_pad = 0,
            .overlay_actions = static_cast<std::uint32_t>(raw_game) | shell_active,
            .shell_triggers = shell_triggers,
            .radial_held = radial_held,
        };
    }

    suppressed_game_bits_ = static_cast<std::uint16_t>(suppressed_game_bits_ & raw_game);
    const auto effective = static_cast<std::uint16_t>(raw_game & ~suppressed_game_bits_);
    constexpr int kByte = 8;
    const auto ps1_pad = static_cast<std::uint16_t>((effective >> kByte) | (effective << kByte));
    return RouterOutput{
        .game_pad = ps1_pad,
        .overlay_actions = 0,
        .shell_triggers = shell_triggers,
        .radial_held = radial_held,
    };
}

std::span<const ActionSpec> ActionRegistry() {
    return kActionSpecs;
}

std::span<const InputSettingSpec> InputSettingsRegistry() {
    return kInputSettingSpecs;
}

Keybindings DefaultKeybindings() {
    Keybindings out;
    for (const ActionSpec& spec : kActionSpecs) {
        const auto idx = static_cast<std::size_t>(spec.action);
        out.keys[idx] = SplitCsv(spec.default_keys);
        out.pad[idx] = SplitCsv(spec.default_pad);
    }
    return out;
}

std::string_view PadButtonName(PadButton button) {
    return InputActionName(static_cast<InputAction>(button));
}

std::string_view InputActionName(InputAction action) {
    for (const ActionSpec& spec : kActionSpecs) {
        if (spec.action == action) {
            return spec.name;
        }
    }
    return {};
}

PadToken ParsePadToken(std::string_view name) {
    const std::string lower = LowerAscii(TrimAscii(name));
    for (const TokenEntry& entry : kPadTokens) {
        if (entry.name == lower) {
            return entry.token;
        }
    }
    return PadToken::None;
}

bool ParsePadChord(std::string_view spec, PadChord& out) {
    out.tokens.clear();
    spec = TrimAscii(spec);
    if (spec.empty()) {
        return false;
    }
    while (!spec.empty()) {
        const auto plus = spec.find('+');
        const PadToken token = ParsePadToken(spec.substr(0, plus));
        if (token == PadToken::None) {
            out.tokens.clear();
            return false;
        }
        out.tokens.push_back(token);
        if (plus == std::string_view::npos) {
            break;
        }
        spec.remove_prefix(plus + 1);
    }
    return !out.tokens.empty();
}

std::string FormatControlsMarkdown() {
    std::size_t w0 = std::string_view("action").size();
    std::size_t w1 = std::string_view("keyboard").size();
    std::size_t w2 = std::string_view("gamepad").size();
    for (const ActionSpec& spec : kActionSpecs) {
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
    for (const ActionSpec& spec : kActionSpecs) {
        const std::string_view keys = spec.default_keys.empty() ? "(none)" : spec.default_keys;
        const std::string_view pad = spec.default_pad.empty() ? "(none)" : spec.default_pad;
        out += "| " + PadColumn(spec.name, w0) + " | " + PadColumn(keys, w1) + " | " +
               PadColumn(pad, w2) + " |\n";
    }
    return out;
}

bool ParseKeybindings(std::string_view toml_text, Keybindings& out, std::string& error) {
    toml::parse_result parsed = toml::parse(toml_text);
    if (!parsed) {
        error = std::string(parsed.error().description());
        return false;
    }
    out = DefaultKeybindings();
    const toml::table* input = parsed["input"].as_table();
    if (!ParseStickSettings(input, out.sticks, error)) {
        return false;
    }
    if (!ParseBindingTable(parsed["input"]["keys"].as_table(), "input.keys", out.keys, false,
                           error)) {
        return false;
    }
    return ParseBindingTable(parsed["input"]["pad"].as_table(), "input.pad", out.pad, true, error);
}

bool LoadKeybindingsFile(const std::filesystem::path& file, Keybindings& out, std::string& error) {
    std::error_code ec;
    if (file.empty() || !std::filesystem::exists(file, ec)) {
        out = DefaultKeybindings();
        return true;
    }
    std::ifstream in(file);
    const std::string text{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    if (!in.good() && !in.eof()) {
        error = "cannot read the file";
        return false;
    }
    return ParseKeybindings(text, out, error);
}

namespace {
bool ParseExact(std::string_view text, auto& value, int base) {
    const char* begin = text.data();
    const char* end = begin + text.size();
    const auto [ptr, ec] = std::from_chars(begin, end, value, base);
    return ec == std::errc{} && ptr == end;
}

bool ParseRouteWord(std::string_view word, RoutePress& out) {
    const auto at = word.find('@');
    if (at == std::string_view::npos) {
        return false;
    }
    const auto dash = word.find('-', at + 1);
    if (dash == std::string_view::npos) {
        return false;
    }
    std::uint16_t mask = 0;
    long from = 0;
    long until = 0;
    if (!ParseExact(word.substr(0, at), mask, 16) ||
        !ParseExact(word.substr(at + 1, dash - (at + 1)), from, 10) ||
        !ParseExact(word.substr(dash + 1), until, 10)) {
        return false;
    }
    out = {mask, from, until};
    return true;
}

}

bool ParseInputScript(std::string_view text, InputScript& out, std::string& error) {
    out = InputScript{};
    std::istringstream lines{std::string(text)};
    std::string line;
    while (std::getline(lines, line)) {
        const auto hash = line.find('#');
        if (hash != std::string::npos) {
            ParseClockDirective(std::string_view(line).substr(hash + 1), out.clock);
            line.resize(hash);
        }
        std::istringstream words(line);
        std::string word;
        while (words >> word) {
            RoutePress press{};
            if (!ParseRouteWord(word, press)) {
                error = word;
                return false;
            }
            out.presses.push_back(press);
        }
    }
    return true;
}

std::uint16_t SampleInputScript(const InputScript& script, long frame, long vsync) {
    const long tick = script.clock == RouteClock::VSync ? vsync : frame;
    std::uint16_t buttons = 0;
    for (const RoutePress& press : script.presses) {
        if (tick >= press.from && tick < press.until) {
            buttons = static_cast<std::uint16_t>(buttons | press.mask);
        }
    }
    return buttons;
}

}
