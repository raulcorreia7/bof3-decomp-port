// Keyboard bindings for the PS1 pad: the `[input.keys]` table of bof3.toml.
#pragma once

#include <array>
#include <cstddef>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace bof3 {

// Order matches the 16 digital PS1 pad bits (bit i = 1 << i in PsyZ / libetc PadRead).
enum class PadButton : std::size_t {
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

struct Keybindings {
    std::array<std::vector<std::string>, kPadButtonCount> keys;
};

// The default keyboard layout (matching PsyZ's stock bindings).
Keybindings DefaultKeybindings();

// The `[input.keys]` name of a PlayStation button (e.g. "cross", "up", "start").
std::string_view PadButtonName(PadButton button);

// Reads the `[input.keys]` table of a bof3.toml text into `out`: `button = "Key"` or
// `button = ["Key", "Other"]`, SDL key names; omitted buttons keep their defaults. False with
// a short reason in `error` on malformed TOML, an unknown button or a wrong value type.
bool ParseKeybindings(std::string_view toml_text, Keybindings& out, std::string& error);

// ParseKeybindings on `file`; a missing file gives the defaults.
bool LoadKeybindingsFile(const std::filesystem::path& file, Keybindings& out, std::string& error);

}  // namespace bof3
