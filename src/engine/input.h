#pragma once

#include "engine/keybindings.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>

namespace engine
{

enum class PadKind : std::uint8_t
{
    Other,
    PlayStation,
    Xbox,
    Switch,
};

class IInput
{
public:
    static constexpr std::size_t kMaxGamepads = 4U;

    IInput() = default;
    IInput(const IInput&) = delete;
    IInput& operator=(const IInput&) = delete;
    virtual ~IInput() = default;

    virtual void Install(std::filesystem::path file) = 0;
    virtual void Close() = 0;

    virtual void SetLayer(InputLayer layer) = 0;
    [[nodiscard]] virtual const Keybindings& CurrentBindings() const noexcept = 0;
    virtual void ApplyBindings(const Keybindings& bindings) = 0;

    [[nodiscard]] virtual PadDeviceState GamepadState() const noexcept = 0;
    [[nodiscard]] virtual int ConnectedGamepadCount() const noexcept = 0;
    [[nodiscard]] virtual float LastGamepadPollUs() const noexcept = 0;

    [[nodiscard]] virtual PadKind ActivePadKind() const noexcept { return PadKind::Other; }

    virtual RouterOutput PollRouter() = 0;
};

class CFakeInput final : public IInput
{
public:
    void Install(std::filesystem::path) override
    {
        m_bindings = DefaultKeybindings();
        m_router.Configure(m_bindings);
        m_installed = true;
    }

    void Close() override
    {
        m_installed = false;
        m_pad_state = PadDeviceState{};
        m_connected_pads = 0;
        m_keyboard_mask = 0U;
    }

    void SetLayer(InputLayer layer) override { m_router.SetLayer(layer); }

    [[nodiscard]] const Keybindings& CurrentBindings() const noexcept override
    {
        return m_bindings;
    }

    void ApplyBindings(const Keybindings& bindings) override
    {
        m_bindings = bindings;
        m_router.Configure(m_bindings);
    }

    [[nodiscard]] PadDeviceState GamepadState() const noexcept override { return m_pad_state; }

    [[nodiscard]] int ConnectedGamepadCount() const noexcept override { return m_connected_pads; }

    [[nodiscard]] float LastGamepadPollUs() const noexcept override { return m_poll_us; }

    RouterOutput PollRouter() override
    {
        if (!m_installed)
        {
            return RouterOutput{};
        }
        if (!m_focused)
        {
            return m_router.Update(0U, PadDeviceState{});
        }
        return m_router.Update(m_keyboard_mask, m_pad_state);
    }

    void SetGamepadState(const PadDeviceState& pad) noexcept { m_pad_state = pad; }

    void SetConnectedGamepads(int count) noexcept { m_connected_pads = count; }

    void SetLastGamepadPollUs(float poll_us) noexcept { m_poll_us = poll_us; }

    void SetKeyboardMask(std::uint32_t mask) noexcept { m_keyboard_mask = mask; }

    void SetFocused(bool focused) noexcept { m_focused = focused; }

    void SuppressHeld(std::uint32_t key_mask, const PadDeviceState& pad)
    {
        m_router.SuppressCurrentHeld(key_mask, pad);
    }

private:
    bool m_installed = false;
    bool m_focused = true;
    Keybindings m_bindings = DefaultKeybindings();
    PadDeviceState m_pad_state{};
    int m_connected_pads = 0;
    float m_poll_us = 0.0F;
    std::uint32_t m_keyboard_mask = 0U;
    InputRouter m_router;
};

} // namespace engine
