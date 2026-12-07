#pragma once

#include <cstddef>
#include <cstdint>

namespace bof3
{
inline constexpr std::uint32_t kThunkSize = 5;
inline constexpr std::uint8_t kTrapOpcode = 0xCC;
inline constexpr std::size_t kFnSlots = 0x00200000u / 4u;

void BindNativeFunction(std::uint32_t address, const void* native);

void ClearNativeRange(std::uint32_t begin, std::uint32_t end);

const void* ResolveNativeFunction(std::uint32_t address);

void WriteHook(std::uint32_t address, std::uint32_t size, const void* native);

void SaveRetailCode(std::uint32_t address, const std::uint8_t* bytes, std::uint32_t size);

void CopyRetailCode(std::uint32_t address, std::uint32_t size, std::uint8_t* out);

}
