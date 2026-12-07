#pragma once

#include <cstdint>

namespace bof3 {
inline constexpr std::uint32_t kRamBase = 0x80000000u;
inline constexpr std::uint32_t kRamSize = 0x00200000u;
inline constexpr std::uint32_t kScratchpadBase = 0x1F800000u;
inline constexpr std::uint32_t kScratchpadSize = 0x00000400u;

void SeedKernelRam();

inline bool InRam(std::uint32_t address) {
    return address - kRamBase < kRamSize;
}

inline std::uint8_t* HostPointer(std::uint32_t address) {
    return reinterpret_cast<std::uint8_t*>(static_cast<std::uintptr_t>(address));
}

}
