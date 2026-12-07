#include "psx/address_space.h"

#include "base/platform.h"

#if !BOF3_PTR32
#include <array>
#include <cstddef>
#endif
#include <cstdint>
#include <cstring>

namespace bof3
{
namespace
{
constexpr std::uint32_t kTcbTablePointer = 0x80000110U;
constexpr std::uint32_t kTcbTable = 0x8000E000U;

#if !BOF3_PTR32
constexpr std::size_t kGuestRamAlign = 16;
alignas(kGuestRamAlign) std::array<std::uint8_t, kRamSize> s_guest_ram{};
alignas(kGuestRamAlign) std::array<std::uint8_t, kScratchpadSize> s_guest_scratchpad{};
#endif
}

#if !BOF3_PTR32
std::uint8_t* HostPointer(std::uint32_t address)
{
    if (InRam(address))
    {
        return s_guest_ram.data() + (address - kRamBase);
    }
    if (InScratchpad(address))
    {
        return s_guest_scratchpad.data() + (address - kScratchpadBase);
    }
    return nullptr;
}

std::uint32_t GuestAddress(const void* host)
{
    const auto addr = reinterpret_cast<std::uintptr_t>(host);
    const auto ram_base = reinterpret_cast<std::uintptr_t>(s_guest_ram.data());
    if (addr >= ram_base && addr - ram_base < kRamSize)
    {
        return kRamBase + static_cast<std::uint32_t>(addr - ram_base);
    }
    const auto sp_base = reinterpret_cast<std::uintptr_t>(s_guest_scratchpad.data());
    if (addr >= sp_base && addr - sp_base < kScratchpadSize)
    {
        return kScratchpadBase + static_cast<std::uint32_t>(addr - sp_base);
    }
    return 0;
}
#endif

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
        return bof3::HostPointer(address);
    }

    std::uint32_t bof3_guest_addr(const void* host)
    {
        return bof3::GuestAddress(host);
    }
}
// NOLINTEND(readability-identifier-naming)
