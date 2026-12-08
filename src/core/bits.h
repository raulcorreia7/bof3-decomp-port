#pragma once

#include <bit>
#include <concepts>
#include <cstdint>
#include <span>

namespace core
{

template <std::unsigned_integral T>
[[nodiscard]] constexpr T AlignDown(T value, T alignment) noexcept
{
    if (alignment == 0)
    {
        return value;
    }
    if (std::has_single_bit(alignment))
    {
        return static_cast<T>(value & static_cast<T>(~static_cast<T>(alignment - 1)));
    }
    return static_cast<T>((value / alignment) * alignment);
}

template <std::unsigned_integral T> [[nodiscard]] constexpr T AlignUp(T value, T alignment) noexcept
{
    if (alignment == 0)
    {
        return value;
    }
    if (std::has_single_bit(alignment))
    {
        const T mask = static_cast<T>(alignment - 1);
        return static_cast<T>((value + mask) & static_cast<T>(~mask));
    }
    const T remainder = static_cast<T>(value % alignment);
    return remainder == 0 ? value : static_cast<T>(value + (alignment - remainder));
}

template <unsigned Bits>
[[nodiscard]] constexpr std::int32_t SignExtend(std::uint32_t value) noexcept
{
    constexpr unsigned kMaxBits = 32U;
    static_assert(Bits >= 1U && Bits <= kMaxBits, "Bits must be in [1, 32]");
    if constexpr (Bits == kMaxBits)
    {
        return static_cast<std::int32_t>(value);
    }
    else
    {
        const std::uint32_t mask = (1U << Bits) - 1U;
        const std::uint32_t sign_bit = 1U << (Bits - 1U);
        const std::uint32_t masked = value & mask;
        return static_cast<std::int32_t>((masked ^ sign_bit) - sign_bit);
    }
}

[[nodiscard]] constexpr std::uint8_t XorChecksum(std::span<const std::uint8_t> data) noexcept
{
    std::uint8_t acc = 0;
    for (const std::uint8_t byte : data)
    {
        acc = static_cast<std::uint8_t>(acc ^ byte);
    }
    return acc;
}

}
