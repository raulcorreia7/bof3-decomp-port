#pragma once

#include "psx/pad_bits.h"

#include "core/raii.h"

#include <array>
#include <cstddef>
#include <cstdint>

struct SDL_Gamepad;

namespace psx
{

[[nodiscard]] std::uint16_t PollDefaultKeyboard();
void MergeGamepadState(SDL_Gamepad* pad, PadDeviceState& out);
[[nodiscard]] PadDeviceState SampleAnyGamepad();
[[nodiscard]] std::uint16_t PadStateToDigital(const PadDeviceState& state) noexcept;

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
    [[nodiscard]] PadKind ActiveKind() const noexcept;
    int Sample(PadDeviceState& out) const;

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

} // namespace psx
