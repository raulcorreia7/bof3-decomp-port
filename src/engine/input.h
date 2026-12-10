#pragma once

#include "engine/keybindings.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>

namespace engine
{

using psx::PadKind;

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

    void Close() override { m_installed = false; }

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

    [[nodiscard]] PadDeviceState GamepadState() const noexcept override { return {}; }

    [[nodiscard]] int ConnectedGamepadCount() const noexcept override { return 0; }

    [[nodiscard]] float LastGamepadPollUs() const noexcept override { return 0.0F; }

    RouterOutput PollRouter() override
    {
        return m_installed ? m_router.Update(0U, PadDeviceState{}) : RouterOutput{};
    }

private:
    bool m_installed = false;
    Keybindings m_bindings = DefaultKeybindings();
    InputRouter m_router;
};

} // namespace engine
