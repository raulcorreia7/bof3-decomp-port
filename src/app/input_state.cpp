// Reads keyboard bindings from bof3.toml's [input.keys] (reloaded when the file changes) and
// combines them with any connected SDL3 gamepad to publish port 0's PS1 controller frame via
// Psyz_PadsSet.
#include "input_state.h"

#include "core/keybindings.h"

#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_keyboard.h>
#include <SDL3/SDL_scancode.h>
#include <SDL3/SDL_stdinc.h>
#include <psyz/input.h>

#include <array>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace bof3 {

namespace {

constexpr int kWatchIntervalFrames = 30;
constexpr std::int16_t kTriggerThreshold = 8000;

struct InputState {
    std::filesystem::path file;
    std::filesystem::file_time_type last_mtime;
    bool has_mtime = false;
    bool active = false;
    int watch_countdown = 0;
    std::array<std::vector<SDL_Scancode>, kPadButtonCount> scancodes{};
};

InputState g_input;

std::string LowerAscii(std::string_view text) {
    std::string out(text);
    for (char& ch : out) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return out;
}

SDL_Scancode ResolveKeyName(std::string_view name) {
    const std::string lower = LowerAscii(name);
    if (lower.empty() || lower == "none" || lower == "unbound") {
        return SDL_SCANCODE_UNKNOWN;
    }

    static constexpr struct {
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

    for (const auto& entry : kAliases) {
        if (entry.alias == lower) {
            return entry.code;
        }
    }
    const std::string owned(name);
    return SDL_GetScancodeFromName(owned.c_str());
}

void CompileBindings(const Keybindings& bindings) {
    for (std::size_t i = 0; i < kPadButtonCount; ++i) {
        g_input.scancodes[i].clear();
        for (const std::string& name : bindings.keys[i]) {
            const SDL_Scancode code = ResolveKeyName(name);
            if (code == SDL_SCANCODE_UNKNOWN) {
                std::fprintf(stderr, "bof3: keybindings: unknown key name '%s'\n", name.c_str());
                continue;
            }
            g_input.scancodes[i].push_back(code);
        }
    }
}

void LoadOrReload(bool log_reload) {
    Keybindings parsed;
    std::string error;
    if (!LoadKeybindingsFile(g_input.file, parsed, error)) {
        std::fprintf(stderr, "bof3: %s: %s\n", g_input.file.string().c_str(), error.c_str());
        return;
    }
    CompileBindings(parsed);
    if (log_reload) {
        std::printf("bof3: reloaded [input.keys] from %s\n", g_input.file.string().c_str());
    }
}

void MaybeReloadFile() {
    if (g_input.file.empty() || --g_input.watch_countdown > 0) {
        return;
    }
    g_input.watch_countdown = kWatchIntervalFrames;
    std::error_code ec;
    const auto mtime = std::filesystem::last_write_time(g_input.file, ec);
    if (ec) {
        return;
    }
    if (!g_input.has_mtime || mtime != g_input.last_mtime) {
        g_input.last_mtime = mtime;
        g_input.has_mtime = true;
        LoadOrReload(true);
    }
}

std::uint16_t ReadKeyboardBits() {
    int key_count = 0;
    const bool* state = SDL_GetKeyboardState(&key_count);
    if (!state || key_count <= 0) {
        return 0;
    }
    std::uint16_t bits = 0;
    for (std::size_t i = 0; i < kPadButtonCount; ++i) {
        for (const SDL_Scancode code : g_input.scancodes[i]) {
            const auto idx = static_cast<int>(code);
            if (idx >= 0 && idx < key_count && state[idx]) {
                bits = static_cast<std::uint16_t>(bits | (1U << i));
                break;
            }
        }
    }
    return bits;
}

// The PS1 pad bits `pad` holds: buttons by position, the triggers as L2 and R2.
std::uint16_t GamepadBits(SDL_Gamepad* pad) {
    std::uint16_t bits = 0;

    static constexpr struct {
        SDL_GamepadButton src;
        PadButton dst;
    } kMap[] = {
        {SDL_GAMEPAD_BUTTON_NORTH, PadButton::Triangle},
        {SDL_GAMEPAD_BUTTON_SOUTH, PadButton::Cross},
        {SDL_GAMEPAD_BUTTON_WEST, PadButton::Square},
        {SDL_GAMEPAD_BUTTON_EAST, PadButton::Circle},
        {SDL_GAMEPAD_BUTTON_DPAD_UP, PadButton::Up},
        {SDL_GAMEPAD_BUTTON_DPAD_DOWN, PadButton::Down},
        {SDL_GAMEPAD_BUTTON_DPAD_LEFT, PadButton::Left},
        {SDL_GAMEPAD_BUTTON_DPAD_RIGHT, PadButton::Right},
        {SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, PadButton::L1},
        {SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, PadButton::R1},
        {SDL_GAMEPAD_BUTTON_LEFT_STICK, PadButton::L3},
        {SDL_GAMEPAD_BUTTON_RIGHT_STICK, PadButton::R3},
        {SDL_GAMEPAD_BUTTON_START, PadButton::Start},
        {SDL_GAMEPAD_BUTTON_BACK, PadButton::Select},
    };

    for (const auto& entry : kMap) {
        if (SDL_GetGamepadButton(pad, entry.src)) {
            bits = static_cast<std::uint16_t>(bits | (1U << static_cast<std::size_t>(entry.dst)));
        }
    }
    if (SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFT_TRIGGER) > kTriggerThreshold) {
        bits = static_cast<std::uint16_t>(bits | (1U << static_cast<std::size_t>(PadButton::L2)));
    }
    if (SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) > kTriggerThreshold) {
        bits = static_cast<std::uint16_t>(bits | (1U << static_cast<std::size_t>(PadButton::R2)));
    }
    return bits;
}

std::uint16_t ReadGamepadBits() {
    int count = 0;
    SDL_JoystickID* ids = SDL_GetGamepads(&count);
    if (!ids) {
        return 0;
    }
    SDL_Gamepad* pad = count > 0 ? SDL_GetGamepadFromID(ids[0]) : nullptr;
    SDL_free(ids);
    return pad ? GamepadBits(pad) : 0;
}

}  // namespace

void InstallInputState(std::filesystem::path file) {
    g_input = InputState{};
    g_input.file = std::move(file);
    g_input.active = true;
    CompileBindings(DefaultKeybindings());
    if (g_input.file.empty()) {
        return;
    }
    std::error_code ec;
    g_input.last_mtime = std::filesystem::last_write_time(g_input.file, ec);
    g_input.has_mtime = !ec;
    LoadOrReload(false);
    g_input.watch_countdown = kWatchIntervalFrames;
}

void PollInputState() {
    if (!g_input.active) {
        return;
    }
    MaybeReloadFile();
    auto pressed = static_cast<std::uint16_t>(ReadKeyboardBits() | ReadGamepadBits());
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
    char frame[PSYZ_PAD_BUF_LEN] = {};
    frame[0] = 0x00;
    frame[1] = static_cast<char>(PSYZ_CTRL_DIGITAL_PAD);
    frame[2] = static_cast<char>((~(pressed >> 8)) & 0xFFU);
    frame[3] = static_cast<char>((~pressed) & 0xFFU);
    Psyz_PadsSet(0, frame, PSYZ_PAD_BUF_LEN);
    std::array<char, PSYZ_PAD_BUF_LEN> disconnected;
    disconnected.fill(static_cast<char>(0xFF));
    Psyz_PadsSet(1, disconnected.data(), PSYZ_PAD_BUF_LEN);
}

}  // namespace bof3
