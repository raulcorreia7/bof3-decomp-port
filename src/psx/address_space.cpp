#include "psx/address_space.h"

#include "psx/arena.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace psx
{
namespace
{
constexpr std::uint32_t kTcbTablePointer = 0x80000110U;
constexpr std::uint32_t kTcbTable = 0x8000E000U;
constexpr std::size_t kGuestRamAlign = 16;
constexpr std::size_t kMaxBssSlabs = 8;

struct BssSlab
{
    std::uint32_t ps1_base = 0U;
    std::uint8_t* host_base = nullptr;
    std::size_t size = 0U;
};

alignas(kGuestRamAlign) std::array<std::uint8_t, kRamSize> s_guest_ram{};

std::array<BssSlab, kMaxBssSlabs> s_bss_slabs{};
std::size_t s_bss_slab_count = 0U;
} // namespace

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

std::uint8_t* HostPointer(std::uint32_t address)
{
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
    for (std::size_t i = 0; i < s_bss_slab_count; ++i)
    {
        const BssSlab& slab = s_bss_slabs[i];
        const auto base_lo =
            static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(slab.host_base));
        const std::uint32_t diff = address - base_lo;
        if (diff < slab.size)
        {
            return slab.host_base + diff;
        }
    }
    if (std::uint8_t* slab = ActiveArenas()->Resolve(kArenaRangeBase); slab != nullptr)
    {
        const auto slab_lo = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(slab));
        const std::uint32_t diff = address - slab_lo;
        if (diff < kArenaTotalBytes)
        {
            return slab + diff;
        }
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

void SeedKernelRam()
{
    std::memcpy(HostPointer(kTcbTablePointer), &kTcbTable, sizeof(kTcbTable));
}

} // namespace psx

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    void* bof3_host_ptr(std::uint32_t address)
    {
        return psx::HostPointer(address);
    }

    std::uint32_t bof3_guest_addr(const void* host)
    {
        return psx::GuestAddress(host);
    }
}
// NOLINTEND(readability-identifier-naming)
