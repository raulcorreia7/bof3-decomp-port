#pragma once

#include <cstddef>
#include <cstdint>

namespace psx
{
inline constexpr std::size_t kFnSlots = 0x00200000u / 4u;

void BindNativeFunction(std::uint32_t address, const void* native);

void ClearNativeRange(std::uint32_t begin, std::uint32_t end);

const void* ResolveNativeFunction(std::uint32_t address);

} // namespace psx
