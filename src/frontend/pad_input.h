#pragma once

#include "psx/pad_bits.h"

#include "core/raii.h"
#include "frontend/host.h"

#include <array>
#include <cstddef>
#include <cstdint>

struct SDL_Gamepad;

namespace frontend
{

[[nodiscard]] std::uint16_t PollDefaultKeyboard();
[[nodiscard]] std::uint16_t TouchPointToPadBit(float x, float y) noexcept;
void MergeGamepadState(SDL_Gamepad* pad, psx::PadDeviceState& out);
[[nodiscard]] psx::PadDeviceState SampleAnyGamepad();
[[nodiscard]] std::uint16_t PadStateToDigital(const psx::PadDeviceState& state) noexcept;

class GamepadPool
{
public:
    static constexpr std::size_t kMaxGamepads = 4U;

    GamepadPool() = default;

    ~GamepadPool() { Close(); }

    GamepadPool(const GamepadPool&) = delete;
    GamepadPool& operator=(const GamepadPool&) = delete;

    bool OpenConnected(bool log_events = false);
    void Close();
    [[nodiscard]] bool HasId(std::uint32_t id) const noexcept;
    SDL_Gamepad* Add(std::uint32_t id, bool log_events = false);
    bool Remove(std::uint32_t id, bool log_events = false);

    [[nodiscard]] std::size_t Size() const noexcept { return m_count; }

    [[nodiscard]] int ConnectedCount() const noexcept;
    [[nodiscard]] psx::PadKind ActiveKind() const noexcept;
    int Sample(psx::PadDeviceState& out) const;

private:
    struct Deleter
    {
        void operator()(SDL_Gamepad* pad) const noexcept;
    };

    struct Slot
    {
        std::uint32_t id = 0U;
        core::UniqueHandle<SDL_Gamepad, Deleter> pad;
    };

    std::array<Slot, kMaxGamepads> m_pads{};
    std::size_t m_count = 0U;
};

class DefaultPadHost final : public IEventListener
{
public:
    static constexpr std::size_t kMaxTouchFingers = 8U;

    DefaultPadHost();
    ~DefaultPadHost() override;

    DefaultPadHost(const DefaultPadHost&) = delete;
    DefaultPadHost& operator=(const DefaultPadHost&) = delete;

    void OnEvent(const SDL_Event& event) override;
    [[nodiscard]] std::uint16_t PollPort1() const;

private:
    struct TouchFinger
    {
        std::uint64_t id = 0U;
        float x = 0.0F;
        float y = 0.0F;
    };

    void UpdateFinger(std::uint64_t id, float x, float y) noexcept;
    void ReleaseFinger(std::uint64_t id) noexcept;
    [[nodiscard]] std::uint16_t PollTouch() const noexcept;

    GamepadPool m_pads;
    std::array<TouchFinger, kMaxTouchFingers> m_fingers{};
    std::size_t m_finger_count = 0U;
};

} // namespace frontend
