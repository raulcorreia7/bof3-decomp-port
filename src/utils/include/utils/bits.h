#pragma once

#include <concepts>
#include <cstdint>
#include <limits>
#include <span>

namespace bof3::utils {

template <std::unsigned_integral T>
[[nodiscard]] constexpr bool IsPowerOfTwo(T value) noexcept {
    return value != 0 && (value & static_cast<T>(value - 1)) == 0;
}

template <std::unsigned_integral T>
[[nodiscard]] constexpr T AlignDown(T value, T alignment) noexcept {
    if (alignment == 0) {
        return value;
    }
    if (IsPowerOfTwo(alignment)) {
        return static_cast<T>(value & static_cast<T>(~static_cast<T>(alignment - 1)));
    }
    return static_cast<T>((value / alignment) * alignment);
}

template <std::unsigned_integral T>
[[nodiscard]] constexpr T AlignUp(T value, T alignment) noexcept {
    if (alignment == 0) {
        return value;
    }
    if (IsPowerOfTwo(alignment)) {
        const T mask = static_cast<T>(alignment - 1);
        return static_cast<T>((value + mask) & static_cast<T>(~mask));
    }
    const T remainder = static_cast<T>(value % alignment);
    return remainder == 0 ? value : static_cast<T>(value + (alignment - remainder));
}

[[nodiscard]] constexpr std::int16_t Clamp16(int value) noexcept {
    constexpr int kMin = std::numeric_limits<std::int16_t>::min();
    constexpr int kMax = std::numeric_limits<std::int16_t>::max();
    if (value < kMin) {
        return std::numeric_limits<std::int16_t>::min();
    }
    if (value > kMax) {
        return std::numeric_limits<std::int16_t>::max();
    }
    return static_cast<std::int16_t>(value);
}

template <unsigned Bits>
[[nodiscard]] constexpr std::int32_t SignExtend(std::uint32_t value) noexcept {
    static_assert(Bits >= 1U && Bits <= 32U, "Bits must be in [1, 32]");
    if constexpr (Bits == 32U) {
        return static_cast<std::int32_t>(value);
    } else {
        const std::uint32_t mask = (1U << Bits) - 1U;
        const std::uint32_t sign_bit = 1U << (Bits - 1U);
        const std::uint32_t masked = value & mask;
        return static_cast<std::int32_t>((masked ^ sign_bit) - sign_bit);
    }
}

[[nodiscard]] constexpr std::uint8_t XorChecksum(std::span<const std::uint8_t> data) noexcept {
    std::uint8_t acc = 0;
    for (const std::uint8_t byte : data) {
        acc = static_cast<std::uint8_t>(acc ^ byte);
    }
    return acc;
}

}  // namespace bof3::utils
