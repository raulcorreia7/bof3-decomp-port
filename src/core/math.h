#pragma once

#include <concepts>

namespace core
{

template <typename T>
    requires std::integral<T> || std::floating_point<T>
[[nodiscard]] constexpr T Clamp(T value, T lo, T hi) noexcept
{
    return value < lo ? lo : (hi < value ? hi : value);
}

}
