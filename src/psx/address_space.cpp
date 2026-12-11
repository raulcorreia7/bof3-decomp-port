#include "psx/address_space.h"

#include "psx/arena.h"

#include "core/memory.h"
#include "platform/platform.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <span>

namespace psx
{
namespace
{
constexpr std::uint32_t kTcbTablePointer = 0x80000110U;
constexpr std::uint32_t kTcbTable = 0x8000E000U;
constexpr std::size_t kGuestRamAlign = 16;
constexpr std::size_t kMaxResidentRegions = 16384U;
constexpr std::uint32_t kResidentWindowBase = 0x40000000U;
constexpr std::uint32_t kResidentWindowSize = 0x40000000U;
constexpr std::size_t kResidentAlign = 16U;
constexpr std::uint32_t kStaticWindowBase = 0x30000000U;
constexpr std::uint32_t kStaticWindowHalf = 0x10000000U;
constexpr std::uint64_t kGpuTagTermAddr = 0x00FFFFFFFFFFFFFFULL;
constexpr unsigned kHighWordShift = 32U;

alignas(kGuestRamAlign) std::uint8_t s_static_anchor = 0U;

struct ResidentRegion
{
    std::uint8_t* host_base = nullptr;
    std::size_t size = 0U;
    std::uint32_t guest_base = 0U;
};

struct HostRegionEntry
{
    std::uintptr_t host_begin = 0U;
    std::size_t size = 0U;
    std::uint32_t guest_base = 0U;
};

alignas(kGuestRamAlign) std::array<std::uint8_t, kRamSize> s_guest_ram{};

std::array<ResidentRegion, kMaxResidentRegions> s_resident_regions{};
std::array<HostRegionEntry, kMaxResidentRegions> s_resident_host_index{};
std::size_t s_resident_region_count = 0U;
std::uint32_t s_resident_next_offset = 0U;
bool s_resident_host_index_dirty = false;
std::uintptr_t s_resident_min = std::numeric_limits<std::uintptr_t>::max();
std::uintptr_t s_resident_max = 0U;
bool s_gpu_tag_host_fallback = false;

void EnsureResidentHostIndex() noexcept
{
    if (!s_resident_host_index_dirty)
    {
        return;
    }
    for (std::size_t i = 0; i < s_resident_region_count; ++i)
    {
        const ResidentRegion& r = s_resident_regions[i];
        s_resident_host_index[i] = HostRegionEntry{
            .host_begin = reinterpret_cast<std::uintptr_t>(r.host_base),
            .size = r.size,
            .guest_base = r.guest_base,
        };
    }
    std::sort(s_resident_host_index.begin(),
              s_resident_host_index.begin() + static_cast<std::ptrdiff_t>(s_resident_region_count),
              [](const HostRegionEntry& a, const HostRegionEntry& b) noexcept
              { return a.host_begin < b.host_begin; });
    s_resident_host_index_dirty = false;
}

bool InMainExecutableImage(std::uintptr_t addr) noexcept
{
    const core::ProcessImageRange img = core::MainExecutableImageRange();
    return img.begin < img.end && addr >= img.begin && addr < img.end;
}

std::uint32_t PackStaticAddress(std::uintptr_t addr) noexcept
{
    if (!InMainExecutableImage(addr))
    {
        return 0U;
    }
    const auto delta =
        static_cast<std::int64_t>(addr) -
        static_cast<std::int64_t>(reinterpret_cast<std::uintptr_t>(&s_static_anchor));
    constexpr auto kHalf = static_cast<std::int64_t>(kStaticWindowHalf);
    if (delta > -kHalf && delta < kHalf)
    {
        return kStaticWindowBase + static_cast<std::uint32_t>(delta);
    }
    return 0U;
}

std::uint8_t* UnpackStaticAddress(std::uint32_t address) noexcept
{
    std::uint8_t* const host = &s_static_anchor + (static_cast<std::int64_t>(address) -
                                                   static_cast<std::int64_t>(kStaticWindowBase));
    return InMainExecutableImage(reinterpret_cast<std::uintptr_t>(host)) ? host : nullptr;
}
}

void ClearResidentRegions() noexcept
{
    s_resident_region_count = 0U;
    s_resident_next_offset = 0U;
    s_resident_host_index_dirty = false;
    s_resident_min = std::numeric_limits<std::uintptr_t>::max();
    s_resident_max = 0U;
}

void RegisterResidentRegion(std::uint8_t* host_base, std::size_t size) noexcept
{
    if (host_base == nullptr || size == 0U || s_resident_region_count >= kMaxResidentRegions)
    {
        return;
    }
    const std::size_t aligned = (size + (kResidentAlign - 1U)) & ~(kResidentAlign - 1U);
    if (aligned > static_cast<std::size_t>(kResidentWindowSize - s_resident_next_offset))
    {
        return;
    }
    s_resident_regions[s_resident_region_count++] = ResidentRegion{
        .host_base = host_base,
        .size = size,
        .guest_base = kResidentWindowBase + s_resident_next_offset,
    };
    s_resident_next_offset += static_cast<std::uint32_t>(aligned);
    s_resident_host_index_dirty = true;
    const auto begin = reinterpret_cast<std::uintptr_t>(host_base);
    s_resident_min = std::min(s_resident_min, begin);
    s_resident_max = std::max(s_resident_max, begin + size);
}

std::uint8_t* HostPointer(std::uint32_t address)
{
    if (address - kResidentWindowBase < s_resident_next_offset && s_resident_region_count > 0U)
    {
        const std::span regions(s_resident_regions.data(), s_resident_region_count);
        const auto it = std::ranges::upper_bound(regions, address, {}, &ResidentRegion::guest_base);
        if (it != regions.begin())
        {
            const ResidentRegion& r = *(it - 1);
            const std::uint32_t off = address - r.guest_base;
            if (off < r.size)
            {
                return r.host_base + off;
            }
        }
        return nullptr;
    }
    if (address - (kStaticWindowBase - kStaticWindowHalf) < 2U * kStaticWindowHalf)
    {
        return UnpackStaticAddress(address);
    }
    if (std::uint8_t* arena_ptr = ActiveArenas()->Resolve(address); arena_ptr != nullptr)
    {
        return arena_ptr;
    }
    if (InRam(address))
    {
        return s_guest_ram.data() + (address - kRamBase);
    }
    return nullptr;
}

std::uint32_t GuestAddress(const void* host)
{
    if (const std::uint32_t arena_addr = ActiveArenas()->GuestAddress(host); arena_addr != 0U)
    {
        return arena_addr;
    }
    const auto addr = reinterpret_cast<std::uintptr_t>(host);
    const auto ram_base = reinterpret_cast<std::uintptr_t>(s_guest_ram.data());
    if (addr >= ram_base && addr - ram_base < kRamSize)
    {
        return kRamBase + static_cast<std::uint32_t>(addr - ram_base);
    }
    return 0U;
}

std::uint32_t PackableGuestAddress(const void* host)
{
    if (host == nullptr)
    {
        return 0U;
    }
    if (const std::uint32_t guest = GuestAddress(host); guest != 0U)
    {
        return guest;
    }
    const auto addr = reinterpret_cast<std::uintptr_t>(host);
    if (s_resident_region_count > 0U && addr >= s_resident_min && addr < s_resident_max)
    {
        EnsureResidentHostIndex();
        const std::span index(s_resident_host_index.data(), s_resident_region_count);
        const auto it = std::ranges::upper_bound(index, addr, {}, &HostRegionEntry::host_begin);
        if (it != index.begin())
        {
            const HostRegionEntry& e = *(it - 1);
            if (addr >= e.host_begin && addr - e.host_begin < e.size)
            {
                return e.guest_base + static_cast<std::uint32_t>(addr - e.host_begin);
            }
        }
    }
    return PackStaticAddress(reinterpret_cast<std::uintptr_t>(host));
}

std::uint64_t EncodeGpuTagAddress(const void* host) noexcept
{
    const auto raw = reinterpret_cast<std::uintptr_t>(host);
    if (raw == 0U)
    {
        return 0ULL;
    }
    const auto masked = static_cast<std::uint64_t>(raw) & kGpuTagTermAddr;
    if (masked == kGpuTagTermAddr)
    {
        return kGpuTagTermAddr;
    }
    if (const std::uint32_t guest = PackableGuestAddress(host); guest != 0U)
    {
        return static_cast<std::uint64_t>(guest);
    }
    s_gpu_tag_host_fallback = true;
    return masked;
}

bool HasGpuTagHostFallback() noexcept
{
    return s_gpu_tag_host_fallback;
}

void ClearGpuTagHostFallback() noexcept
{
    s_gpu_tag_host_fallback = false;
}

void* DecodeGpuTagAddress(std::uint64_t addr) noexcept
{
    const std::uint64_t masked = addr & kGpuTagTermAddr;
    if (masked == kGpuTagTermAddr || masked == 0ULL)
    {
        return nullptr;
    }
    if ((masked >> kHighWordShift) == 0ULL)
    {
        if (std::uint8_t* host = HostPointer(static_cast<std::uint32_t>(masked)); host != nullptr)
        {
            return host;
        }
    }
    return reinterpret_cast<void*>(static_cast<std::uintptr_t>(masked));
}

void ResetGuestRam() noexcept
{
    s_guest_ram.fill(0U);
}

std::span<const std::uint8_t> LowGuestRam() noexcept
{
    constexpr std::size_t kLowGuestRamBytes = 0x10000U;
    return {s_guest_ram.data(), kLowGuestRamBytes};
}

bool RestoreLowGuestRam(std::span<const std::uint8_t> bytes) noexcept
{
    constexpr std::size_t kLowGuestRamBytes = 0x10000U;
    if (bytes.size() != kLowGuestRamBytes)
    {
        return false;
    }
    std::memcpy(s_guest_ram.data(), bytes.data(), kLowGuestRamBytes);
    return true;
}

void SeedKernelRam()
{
    core::MemoryCopy(HostPointer(kTcbTablePointer), &kTcbTable, sizeof(kTcbTable));
}

}

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    void* bof3_host_ptr(std::uint32_t address)
    {
        return psx::HostPointer(address);
    }

    std::uint32_t bof3_guest_addr(const void* host)
    {
        return psx::PackableGuestAddress(host);
    }

    std::uint64_t bof3_ot_encode_addr(std::uintptr_t addr)
    {
        return psx::EncodeGpuTagAddress(reinterpret_cast<const void*>(addr));
    }

    void* bof3_ot_decode_addr(std::uint64_t addr)
    {
        return psx::DecodeGpuTagAddress(addr);
    }
}
// NOLINTEND(readability-identifier-naming)
