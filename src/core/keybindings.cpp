// Keyboard bindings for the PS1 pad, read from the `[input.keys]` table of bof3.toml.
#include "core/keybindings.h"

#include <array>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#define TOML_EXCEPTIONS 0
#include <toml++/toml.hpp>

namespace bof3 {

namespace {

constexpr std::array<std::string_view, kPadButtonCount> kButtonNames = {
    "l2",     "r2", "l1", "r1",    "triangle", "circle", "cross", "square",
    "select", "l3", "r3", "start", "up",       "right",  "down",  "left",
};

std::size_t FindButtonIndex(std::string_view name) {
    for (std::size_t i = 0; i < kButtonNames.size(); ++i) {
        if (name == kButtonNames[i]) {
            return i;
        }
    }
    return kPadButtonCount;
}

// `button = "Key"` or `button = ["Key", "Other"]`; false on any other value type.
bool ReadKeys(const toml::node& node, std::vector<std::string>& out) {
    out.clear();
    if (const auto key = node.value<std::string>()) {
        out.push_back(*key);
        return true;
    }
    const toml::array* list = node.as_array();
    if (list == nullptr) {
        return false;
    }
    for (const toml::node& item : *list) {
        const auto key = item.value<std::string>();
        if (!key) {
            return false;
        }
        out.push_back(*key);
    }
    return true;
}

}  // namespace

Keybindings DefaultKeybindings() {
    Keybindings out;
    constexpr std::array<std::string_view, kPadButtonCount> kDefaults = {
        "W",         "E", "Q", "R",      "S",  "D",     "X",    "Z",
        "Backspace", "1", "2", "Return", "Up", "Right", "Down", "Left",
    };
    for (std::size_t i = 0; i < kPadButtonCount; ++i) {
        out.keys[i] = {std::string(kDefaults[i])};
    }
    return out;
}

std::string_view PadButtonName(PadButton button) {
    const auto idx = static_cast<std::size_t>(button);
    return idx < kButtonNames.size() ? kButtonNames[idx] : std::string_view{};
}

bool ParseKeybindings(std::string_view toml_text, Keybindings& out, std::string& error) {
    toml::parse_result parsed = toml::parse(toml_text);
    if (!parsed) {
        error = std::string(parsed.error().description());
        return false;
    }
    out = DefaultKeybindings();
    const toml::table* keys = parsed["input"]["keys"].as_table();
    if (keys == nullptr) {
        return true;
    }
    for (const auto& [name, node] : *keys) {
        const std::size_t index = FindButtonIndex(name.str());
        if (index == kPadButtonCount) {
            error = "unknown button [input.keys] " + std::string(name.str());
            return false;
        }
        if (!ReadKeys(node, out.keys[index])) {
            error = "[input.keys] " + std::string(name.str()) + " must be a key name or a list";
            return false;
        }
    }
    return true;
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

}  // namespace bof3
