#pragma once

#include <algorithm>
#include <concepts>
#include <type_traits>

namespace core
{

template <typename T>
    requires std::integral<T> || std::floating_point<T>
[[nodiscard]] constexpr T Clamp(T value, T lo, T hi) noexcept
{
    return value < lo ? lo : (hi < value ? hi : value);
}

template <typename T, typename U>
    requires std::integral<T> && std::integral<U>
[[nodiscard]] constexpr std::common_type_t<T, U> CeilDiv(T value, U divisor) noexcept
{
    using R = std::common_type_t<T, U>;
    const R quotient = static_cast<R>(value) / static_cast<R>(divisor);
    const R remainder = static_cast<R>(value) % static_cast<R>(divisor);
    return (remainder != 0 && ((remainder > 0) == (static_cast<R>(divisor) > 0)))
               ? static_cast<R>(quotient + 1)
               : quotient;
}

template <typename T, typename U>
    requires std::integral<T> && std::integral<U>
[[nodiscard]] constexpr std::common_type_t<T, U> DivRoundNearest(T value, U divisor) noexcept
{
    using R = std::common_type_t<T, U>;
    const R v = static_cast<R>(value);
    const R d = static_cast<R>(divisor);
    return static_cast<R>((v + d / 2) / d);
}

template <typename T>
    requires std::integral<T> || std::floating_point<T>
[[nodiscard]] constexpr T MoveTowards(T current, T target, T max_delta) noexcept
{
    if (current < target)
    {
        return std::min(target, static_cast<T>(current + max_delta));
    }
    if (current > target)
    {
        return std::max(target, static_cast<T>(current - max_delta));
    }
    return current;
}

template <typename T, typename U>
    requires std::integral<T> && std::integral<U>
[[nodiscard]] constexpr std::common_type_t<T, U> PosMod(T value, U modulus) noexcept
{
    using R = std::common_type_t<T, U>;
    const R remainder = static_cast<R>(value) % static_cast<R>(modulus);
    return remainder < 0 ? static_cast<R>(remainder + static_cast<R>(modulus)) : remainder;
}

}
