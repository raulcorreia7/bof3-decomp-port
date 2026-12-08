#pragma once

#include "psx/backend.h"

#include "engine/keybindings.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

struct SDL_Gamepad;
union SDL_Event;

namespace engine
{

class InputManager
{
public:
    static constexpr std::size_t kMaxGamepads = 4U;

    InputManager() = default;
    ~InputManager();

    InputManager(const InputManager&) = delete;
    InputManager& operator=(const InputManager&) = delete;

    void Install(std::filesystem::path file);
    void Close();

    void SetLayer(InputLayer layer);
    [[nodiscard]] const Keybindings& CurrentBindings() const noexcept;
    void ApplyBindings(const Keybindings& bindings);

    [[nodiscard]] PadDeviceState GamepadState();
    [[nodiscard]] int ConnectedGamepadCount() const;
    [[nodiscard]] std::size_t CopyGamepadHandles(std::span<SDL_Gamepad*> out) const noexcept;

    [[nodiscard]] float LastGamepadPollUs() const noexcept { return m_last_pad_poll_us; }

    RouterOutput PollRouter();

    static InputManager* Active() noexcept;

private:
    struct ConnectedPad
    {
        std::uint32_t id = 0;
        SDL_Gamepad* pad = nullptr;
        std::string name;
    };

    static void OnSdlEvent(const SDL_Event* event);

    void CompileBindings(const Keybindings& bindings);
    void LoadOrReload(bool log_reload);
    void MaybeReloadFile();
    void AddGamepad(std::uint32_t id);
    void RemoveGamepad(std::uint32_t id);
    static constexpr std::size_t kMaxHiddenKeys = 32U;

    struct HiddenKeys
    {
        std::array<int, kMaxHiddenKeys> codes{};
        std::size_t count = 0U;
    };

    std::uint32_t ReadShellKeyboardActions(const bool* state, int key_count,
                                           HiddenKeys& hidden) const;
    std::uint32_t ReadKeyboardActions() const;
    PadDeviceState ReadGamepadState();

    std::filesystem::path m_file;
    bool m_active = false;
    Keybindings m_current_bindings = DefaultKeybindings();
    std::array<std::vector<Chord<int>>, kInputActionCount> m_key_chords{};
    std::array<ConnectedPad, kMaxGamepads> m_pads{};
    std::size_t m_pad_count = 0U;
    PadDeviceState m_last_pad_state{};
    float m_last_pad_poll_us = 0.0F;
    InputRouter m_router;
    psx::OverlaySdlEventFn m_prev_event_cb = nullptr;
};

void SetInputLayer(InputLayer layer);
[[nodiscard]] Keybindings CurrentKeybindings();
void ApplyKeybindings(const Keybindings& bindings);
[[nodiscard]] PadDeviceState CurrentGamepadState();
[[nodiscard]] int ConnectedGamepadCount();
[[nodiscard]] float LastGamepadPollUs();

} // namespace engine
