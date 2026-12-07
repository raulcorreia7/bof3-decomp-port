#pragma once

#include "base/platform.h"

#include <cstdint>

namespace bof3
{
inline constexpr std::uint32_t kRamBase = 0x80000000u;
inline constexpr std::uint32_t kRamSize = 0x00200000u;
inline constexpr std::uint32_t kScratchpadBase = 0x1F800000u;
inline constexpr std::uint32_t kScratchpadSize = 0x00000400u;

void SeedKernelRam();

inline bool InRam(std::uint32_t address)
{
    return address - kRamBase < kRamSize;
}

inline bool InScratchpad(std::uint32_t address)
{
    return address - kScratchpadBase < kScratchpadSize;
}

#if BOF3_PTR32
inline std::uint8_t* HostPointer(std::uint32_t address)
{
    return reinterpret_cast<std::uint8_t*>(static_cast<std::uintptr_t>(address));
}

inline std::uint32_t GuestAddress(const void* host)
{
    return static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(host));
}
#else
std::uint8_t* HostPointer(std::uint32_t address);
std::uint32_t GuestAddress(const void* host);
#endif

}
