#include "psx/address_space.h"

#include "psx/arena.h"

#include "platform/platform.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>

namespace psx
{
namespace
{
constexpr std::uint32_t kTcbTablePointer = 0x80000110U;
constexpr std::uint32_t kTcbTable = 0x8000E000U;
constexpr std::size_t kGuestRamAlign = 16;
constexpr std::size_t kMaxBssSlabs = 8;
constexpr std::size_t kMaxResidentRegions = 1024U;
constexpr std::uint32_t kResidentWindowBase = 0x40000000U;
constexpr unsigned kResidentRegionShift = 20U;
constexpr std::uint32_t kResidentRegionLimit = 1U << kResidentRegionShift;
constexpr std::uint32_t kResidentOffsetMask = kResidentRegionLimit - 1U;
constexpr std::uint32_t kResidentWindowSize = static_cast<std::uint32_t>(kMaxResidentRegions)
                                              << kResidentRegionShift;
constexpr std::uint32_t kStaticWindowBase = 0x30000000U;
constexpr std::uint32_t kStaticWindowHalf = 0x10000000U;
constexpr std::uint64_t kGpuTagTermAddr = 0x00FFFFFFFFFFFFFFULL;
constexpr unsigned kHighWordShift = 32U;

alignas(kGuestRamAlign) std::uint8_t s_static_anchor = 0U;

struct BssSlab
{
    std::uint32_t ps1_base = 0U;
    std::uint8_t* host_base = nullptr;
    std::size_t size = 0U;
};

struct ResidentRegion
{
    std::uint8_t* host_base = nullptr;
    std::size_t size = 0U;
};

struct SortedResidentEntry
{
    std::uintptr_t begin = 0U;
    std::uintptr_t end = 0U;
    std::uint32_t index = 0U;
};

alignas(kGuestRamAlign) std::array<std::uint8_t, kRamSize> s_guest_ram{};

std::array<BssSlab, kMaxBssSlabs> s_bss_slabs{};
std::size_t s_bss_slab_count = 0U;

std::array<ResidentRegion, kMaxResidentRegions> s_resident_regions{};
std::size_t s_resident_region_count = 0U;
std::array<SortedResidentEntry, kMaxResidentRegions> s_sorted_regions{};
std::size_t s_sorted_region_count = 0U;
std::uintptr_t s_resident_min = std::numeric_limits<std::uintptr_t>::max();
std::uintptr_t s_resident_max = 0U;
bool s_gpu_tag_host_fallback = false;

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

void ClearBssSlabs() noexcept
{
    s_bss_slab_count = 0U;
}

void RegisterBssSlab(std::uint32_t ps1_base, std::uint8_t* host_base, std::size_t size) noexcept
{
    if (host_base == nullptr || size == 0U || s_bss_slab_count >= kMaxBssSlabs)
    {
        return;
    }
    s_bss_slabs[s_bss_slab_count++] = BssSlab{
        .ps1_base = ps1_base,
        .host_base = host_base,
        .size = size,
    };
}

void ClearResidentRegions() noexcept
{
    s_resident_region_count = 0U;
    s_sorted_region_count = 0U;
    s_resident_min = std::numeric_limits<std::uintptr_t>::max();
    s_resident_max = 0U;
}

void RegisterResidentRegion(std::uint8_t* host_base, std::size_t size) noexcept
{
    if (s_resident_region_count >= kMaxResidentRegions)
    {
        return;
    }
    const auto idx = static_cast<std::uint32_t>(s_resident_region_count);
    s_resident_regions[s_resident_region_count++] = ResidentRegion{
        .host_base = host_base,
        .size = size,
    };
    if (host_base == nullptr || size == 0U || size > kResidentRegionLimit)
    {
        return;
    }
    const auto begin = reinterpret_cast<std::uintptr_t>(host_base);
    const std::uintptr_t end = begin + size;
    const SortedResidentEntry entry{.begin = begin, .end = end, .index = idx};
    std::size_t pos = s_sorted_region_count;
    while (pos > 0U && s_sorted_regions[pos - 1U].begin > begin)
    {
        s_sorted_regions[pos] = s_sorted_regions[pos - 1U];
        --pos;
    }
    s_sorted_regions[pos] = entry;
    ++s_sorted_region_count;
    s_resident_min = std::min(s_resident_min, begin);
    s_resident_max = std::max(s_resident_max, end);
}

std::uint8_t* HostPointer(std::uint32_t address)
{
    if (address - kResidentWindowBase < kResidentWindowSize)
    {
        const std::size_t idx = (address - kResidentWindowBase) >> kResidentRegionShift;
        const std::size_t off = address & kResidentOffsetMask;
        if (idx < s_resident_region_count && s_resident_regions[idx].host_base != nullptr &&
            off < s_resident_regions[idx].size)
        {
            return s_resident_regions[idx].host_base + off;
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
    for (std::size_t i = 0; i < s_bss_slab_count; ++i)
    {
        const BssSlab& slab = s_bss_slabs[i];
        if (address >= slab.ps1_base && address - slab.ps1_base < slab.size)
        {
            return slab.host_base + (address - slab.ps1_base);
        }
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
    for (std::size_t i = 0; i < s_bss_slab_count; ++i)
    {
        const BssSlab& slab = s_bss_slabs[i];
        const auto host_base = reinterpret_cast<std::uintptr_t>(slab.host_base);
        if (addr >= host_base && addr - host_base < slab.size)
        {
            return slab.ps1_base + static_cast<std::uint32_t>(addr - host_base);
        }
    }
    const auto ram_base = reinterpret_cast<std::uintptr_t>(s_guest_ram.data());
    if (addr >= ram_base && addr - ram_base < kRamSize)
    {
        return kRamBase + static_cast<std::uint32_t>(addr - ram_base);
    }
    return 0U;
}

namespace
{
std::uint32_t FindResidentGuestAddress(std::uintptr_t addr) noexcept
{
    if (addr < s_resident_min || addr >= s_resident_max)
    {
        return 0U;
    }
    std::size_t lo = 0U;
    std::size_t hi = s_sorted_region_count;
    while (lo < hi)
    {
        const std::size_t mid = lo + ((hi - lo) >> 1U);
        if (s_sorted_regions[mid].begin <= addr)
        {
            lo = mid + 1U;
        }
        else
        {
            hi = mid;
        }
    }
    if (lo > 0U)
    {
        const SortedResidentEntry& entry = s_sorted_regions[lo - 1U];
        if (addr < entry.end)
        {
            return kResidentWindowBase | (entry.index << kResidentRegionShift) |
                   static_cast<std::uint32_t>(addr - entry.begin);
        }
    }
    return 0U;
}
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
    if (const std::uint32_t resident = FindResidentGuestAddress(addr); resident != 0U)
    {
        return resident;
    }
    return PackStaticAddress(addr);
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

void SeedKernelRam()
{
    std::memcpy(HostPointer(kTcbTablePointer), &kTcbTable, sizeof(kTcbTable));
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
