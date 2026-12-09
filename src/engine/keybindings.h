#pragma once

#include "core/strings.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace engine
{
enum class PadButton : std::size_t
{
    L2 = 0,
    R2 = 1,
    L1 = 2,
    R1 = 3,
    Triangle = 4,
    Circle = 5,
    Cross = 6,
    Square = 7,
    Select = 8,
    L3 = 9,
    R3 = 10,
    Start = 11,
    Up = 12,
    Right = 13,
    Down = 14,
    Left = 15,
    Count = 16,
};

constexpr std::size_t kPadButtonCount = static_cast<std::size_t>(PadButton::Count);

enum class InputAction : std::size_t
{
    L2 = 0,
    R2 = 1,
    L1 = 2,
    R1 = 3,
    Triangle = 4,
    Circle = 5,
    Cross = 6,
    Square = 7,
    Select = 8,
    L3 = 9,
    R3 = 10,
    Start = 11,
    Up = 12,
    Right = 13,
    Down = 14,
    Left = 15,
    Menu = 16,
    Help = 17,
    Radial = 18,
    FastForward = 19,
    QuickSave = 20,
    QuickLoad = 21,
    PrevSlot = 22,
    NextSlot = 23,
    Rewind = 24,
    Fullscreen = 25,
    Screenshot = 26,
    Pause = 27,
    SoftReset = 28,
    FastForwardCycle = 29,
    MetricsHud = 30,
    Count = 31,
};

constexpr std::size_t kInputActionCount = static_cast<std::size_t>(InputAction::Count);

enum class PadToken : std::uint8_t
{
    None = 0,
    South,
    East,
    West,
    North,
    DpadUp,
    DpadDown,
    DpadLeft,
    DpadRight,
    LeftShoulder,
    RightShoulder,
    LeftTrigger,
    RightTrigger,
    LeftStick,
    RightStick,
    Start,
    Back,
    Guide,
    LeftStickUp,
    LeftStickDown,
    LeftStickLeft,
    LeftStickRight,
    RightStickUp,
    RightStickDown,
    RightStickLeft,
    RightStickRight,
    Count,
};

constexpr std::size_t kPadTokenCount = static_cast<std::size_t>(PadToken::Count);

inline constexpr float kDefaultLeftDeadzone = 0.25F;
inline constexpr float kDefaultLeftDiagonal = 0.35F;
inline constexpr float kDefaultRightDeadzone = 0.35F;
inline constexpr float kDefaultTriggerThreshold = 0.25F;

enum class SettingClass : std::uint8_t
{
    Comfort,
    Assist,
};

struct InputSettingSpec
{
    std::string_view key;
    SettingClass kind = SettingClass::Comfort;
    float default_value = 0.0F;
    float min_value = 0.0F;
    float max_value = 0.0F;
    std::string_view description;
};

struct ActionSpec
{
    InputAction action = InputAction::Count;
    std::string_view name;
    std::string_view default_keys;
    std::string_view default_pad;
    std::string_view source;
    bool is_pad_button = false;
};

struct PadChipSpec
{
    std::uint16_t bit = 0;
    std::string_view label;
};

struct StickConfig
{
    float left_deadzone = kDefaultLeftDeadzone;
    float left_diagonal = kDefaultLeftDiagonal;
    float right_deadzone = kDefaultRightDeadzone;
    float trigger_threshold = kDefaultTriggerThreshold;

    bool operator==(const StickConfig&) const = default;
};

struct Keybindings
{
    std::array<std::vector<std::string>, kInputActionCount> keys;
    std::array<std::vector<std::string>, kInputActionCount> pad;
    StickConfig sticks;
};

struct PadDeviceState
{
    std::array<bool, kPadTokenCount> buttons{};
    float left_x = 0.0F;
    float left_y = 0.0F;
    float right_x = 0.0F;
    float right_y = 0.0F;
    float left_trigger = 0.0F;
    float right_trigger = 0.0F;
};

enum class InputLayer : std::uint8_t
{
    Game,
    Overlay,
};

struct RouterOutput
{
    std::uint16_t game_pad = 0;
    std::uint32_t overlay_actions = 0;
    std::uint32_t shell_active = 0;
    std::uint32_t shell_triggers = 0;
    bool radial_held = false;
};

template <typename Token> struct Chord
{
    std::vector<Token> tokens;
};

using PadChord = Chord<PadToken>;

template <typename Token, typename ParseFn>
[[nodiscard]] bool ParseChord(std::string_view spec, Token invalid, ParseFn parse_token,
                              Chord<Token>& out)
{
    out.tokens.clear();
    const auto parts = core::SplitTrimmed(spec, '+', false);
    if (parts.empty())
    {
        return false;
    }
    for (const std::string_view part : parts)
    {
        const Token token = parse_token(part);
        if (token == invalid)
        {
            out.tokens.clear();
            return false;
        }
        out.tokens.push_back(token);
    }
    return true;
}

template <typename Token, typename ParseFn, typename OnInvalidFn>
void CompileChords(const std::array<std::vector<std::string>, kInputActionCount>& specs,
                   Token invalid, ParseFn parse_token, OnInvalidFn on_invalid,
                   std::array<std::vector<Chord<Token>>, kInputActionCount>& out)
{
    for (std::size_t i = 0; i < kInputActionCount; ++i)
    {
        out[i].clear();
        for (const std::string& spec : specs[i])
        {
            Chord<Token> chord;
            if (ParseChord(spec, invalid, parse_token, chord))
            {
                out[i].push_back(std::move(chord));
            }
            else
            {
                on_invalid(spec);
            }
        }
    }
}

class InputRouter
{
public:
    InputRouter();

    void Configure(const Keybindings& bindings);

    void SetLayer(InputLayer layer);

    void SuppressCurrentHeld(std::uint32_t keyboard_action_mask, const PadDeviceState& pad);

    [[nodiscard]] InputLayer Layer() const { return m_layer; }

    [[nodiscard]] RouterOutput Update(std::uint32_t keyboard_action_mask,
                                      const PadDeviceState& pad);

private:
    std::array<std::vector<PadChord>, kInputActionCount> m_pad_chords{};
    StickConfig m_sticks{};
    InputLayer m_layer = InputLayer::Game;
    std::uint16_t m_last_raw_game_bits = 0;
    std::uint16_t m_suppressed_game_bits = 0;
    std::uint32_t m_prev_shell = 0;
};

struct VBlankAnchor
{
    std::string event;
    std::int64_t offset = 0;
};

struct RoutePress
{
    std::uint16_t mask = 0;
    std::int64_t from = 0;
    std::int64_t until = 0;
};

enum class RouteOp : std::uint8_t
{
    Press,
    Release,
    Hold,
    Every,
    WaitVBlanks,
    WaitAt,
    WaitEvent,
    Walk,
};

struct RouteStatement
{
    RouteOp op = RouteOp::Press;
    std::uint16_t mask = 0;
    std::int64_t amount = 0;
    std::int64_t period = 0;
    std::int64_t timeout = 0;
    std::size_t event = 0;
    std::size_t line = 0;
    std::size_t step = 0;
};

struct WalkNavState
{
    std::size_t active_line = 0;
    std::int64_t last_check_vblank = -1;
    std::int64_t nudge_until_vblank = -1;
    std::int32_t last_x = 0;
    std::int32_t last_y = 0;
    int probe_index = 0;
};

struct InputScript
{
    std::vector<RouteStatement> statements;
    std::vector<std::string> events;
    std::vector<std::string> steps{std::string()};
    mutable WalkNavState walk{};
    mutable bool failed = false;
};

inline constexpr std::int64_t kTapVBlanks = 8;

using EventVBlankFn = std::optional<std::int64_t> (*)(std::string_view event);
using PartyPosFn = bool (*)(std::int32_t& x, std::int32_t& y);

[[nodiscard]] std::span<const ActionSpec> ActionRegistry();

[[nodiscard]] std::span<const PadChipSpec> PadInputChips();

[[nodiscard]] std::span<const InputSettingSpec> InputSettingsRegistry();

[[nodiscard]] Keybindings DefaultKeybindings();

[[nodiscard]] std::string_view PadButtonName(PadButton button);

[[nodiscard]] std::string_view InputActionName(InputAction action);

[[nodiscard]] PadToken ParsePadToken(std::string_view name);

[[nodiscard]] std::string_view PadTokenName(PadToken token);

[[nodiscard]] bool ParsePadChord(std::string_view spec, PadChord& out);

[[nodiscard]] std::string FormatControlsMarkdown();

bool ParseKeybindings(std::string_view toml_text, Keybindings& out, std::string& error);

bool LoadKeybindingsFile(const std::filesystem::path& file, Keybindings& out, std::string& error);

bool SaveKeybindingsFile(const std::filesystem::path& file, const Keybindings& bindings);

bool ParseInputScript(std::string_view text, InputScript& out, std::string& error);

[[nodiscard]] bool ParseVBlankAnchor(std::string_view text, VBlankAnchor& out);

[[nodiscard]] std::uint16_t SampleInputScript(const InputScript& script, std::int64_t vblank,
                                              EventVBlankFn event_vblank,
                                              PartyPosFn party_pos = nullptr);

}
