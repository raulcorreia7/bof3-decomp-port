#pragma once

#include <cstdint>

namespace psx
{

inline constexpr std::uint32_t kDecimalBase = 10;
inline constexpr unsigned kBcdHighShift = 4U;
inline constexpr std::uint32_t kBcdLowMask = 0x0FU;

[[nodiscard]] inline constexpr std::uint8_t ToBcd(std::uint32_t value) noexcept
{
    return static_cast<std::uint8_t>(((value / kDecimalBase) << kBcdHighShift) |
                                     (value % kDecimalBase));
}

[[nodiscard]] inline constexpr std::uint32_t FromBcd(std::uint8_t bcd) noexcept
{
    return (static_cast<std::uint32_t>(bcd >> kBcdHighShift) * kDecimalBase) +
           static_cast<std::uint32_t>(bcd & kBcdLowMask);
}

}
