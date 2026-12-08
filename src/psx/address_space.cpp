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

alignas(kGuestRamAlign) std::array<std::uint8_t, kRamSize> s_guest_ram{};

std::uint8_t* s_bss_slab_base = nullptr;
std::size_t s_bss_slab_size = 0U;
} // namespace

void RegisterBssSlab(std::uint8_t* base, std::size_t size) noexcept
{
    s_bss_slab_base = base;
    s_bss_slab_size = size;
}

std::uint8_t* HostPointer(std::uint32_t address)
{
    if (std::uint8_t* arena_ptr = ActiveArenas()->Resolve(address); arena_ptr != nullptr)
    {
        return arena_ptr;
    }
    if (InRam(address))
    {
        return s_guest_ram.data() + (address - kRamBase);
    }
    if (s_bss_slab_base != nullptr && s_bss_slab_size > 0U)
    {
        const auto base_lo =
            static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(s_bss_slab_base));
        const std::uint32_t diff = address - base_lo;
        if (diff < s_bss_slab_size)
        {
            return s_bss_slab_base + diff;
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
