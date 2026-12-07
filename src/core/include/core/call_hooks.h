#pragma once

#include <cstdint>

namespace bof3 {
inline constexpr std::uint32_t kThunkSize = 5;
inline constexpr std::uint8_t kTrapOpcode = 0xCC;

void WriteHook(std::uint32_t address, std::uint32_t size, const void* native);

void SaveRetailCode(std::uint32_t address, const std::uint8_t* bytes, std::uint32_t size);

void CopyRetailCode(std::uint32_t address, std::uint32_t size, std::uint8_t* out);

}
