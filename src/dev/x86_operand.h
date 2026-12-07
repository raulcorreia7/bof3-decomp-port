#pragma once

#include <cstdint>

namespace bof3::dev {
inline constexpr int kNoBaseRegister = -1;
inline constexpr int kEsp = 4;

int BaseRegister(const std::uint8_t* instruction);

}
