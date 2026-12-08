#pragma once

#include <cstdint>

namespace engine
{
inline constexpr int kNoBaseRegister = -1;
inline constexpr int kEsp = 4;

int BaseRegister(const std::uint8_t* instruction);
}
