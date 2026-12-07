#pragma once

#include <array>
#include <cstddef>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace bof3 {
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

Keybindings DefaultKeybindings();

std::string_view PadButtonName(PadButton button);

bool ParseKeybindings(std::string_view toml_text, Keybindings& out, std::string& error);

bool LoadKeybindingsFile(const std::filesystem::path& file, Keybindings& out, std::string& error);

}
