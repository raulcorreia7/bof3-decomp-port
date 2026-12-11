#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

namespace psx
{
inline constexpr std::uint32_t kRamBase = 0x80000000u;
inline constexpr std::uint32_t kRamSize = 0x00200000u;
inline constexpr std::uint32_t kScratchpadBase = 0x1F800000u;
inline constexpr std::uint32_t kScratchpadSize = 0x00000400u;

void ResetGuestRam() noexcept;
void SeedKernelRam();
[[nodiscard]] std::span<const std::uint8_t> LowGuestRam() noexcept;
bool RestoreLowGuestRam(std::span<const std::uint8_t> bytes) noexcept;
void ClearResidentRegions() noexcept;
void RegisterResidentRegion(std::uint8_t* host_base, std::size_t size) noexcept;

inline bool InRam(std::uint32_t address)
{
    return address - kRamBase < kRamSize;
}

inline bool InScratchpad(std::uint32_t address)
{
    return address - kScratchpadBase < kScratchpadSize;
}

std::uint8_t* HostPointer(std::uint32_t address);
std::uint32_t GuestAddress(const void* host);
std::uint32_t PackableGuestAddress(const void* host);
std::uint64_t EncodeGpuTagAddress(const void* host) noexcept;
void* DecodeGpuTagAddress(std::uint64_t addr) noexcept;
[[nodiscard]] bool HasGpuTagHostFallback() noexcept;
void ClearGpuTagHostFallback() noexcept;

} // namespace psx
