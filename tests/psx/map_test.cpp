#include "psx/address_space.h"
#include "psx/memory.h"

#include <cstdint>
#include <cstdio>

int main()
{
    constexpr std::uint32_t kPage = 0x1000U;
    constexpr std::uint32_t kPattern = 0x5A5AA5A5U;
    const std::uint32_t scratchpad = psx::kScratchpadBase & ~(kPage - 1);
    if (!psx::MapFixed(psx::kRamBase, psx::kRamSize, "main RAM") ||
        !psx::MapFixed(scratchpad, kPage, "the scratchpad"))
    {
        std::printf("map test: FAIL: the fixed mappings are not available\n");
        return 1;
    }

    auto* ram_end = psx::HostPointer(psx::kRamBase + psx::kRamSize - sizeof(kPattern));
    auto* pad = psx::HostPointer(psx::kScratchpadBase);
    *reinterpret_cast<volatile std::uint32_t*>(ram_end) = kPattern;
    *reinterpret_cast<volatile std::uint32_t*>(pad) = kPattern;
    const bool readable = *reinterpret_cast<volatile std::uint32_t*>(ram_end) == kPattern &&
                          *reinterpret_cast<volatile std::uint32_t*>(pad) == kPattern;
    const bool executable = psx::SetExecutable(psx::kRamBase, kPage, true) &&
                            psx::SetExecutable(psx::kRamBase, kPage, false);
    std::printf("map test: %s: RAM at 0x%08X and the scratchpad at 0x%08X%s\n",
                readable && executable ? "ok" : "FAIL", psx::kRamBase, scratchpad,
                executable ? "" : "; page protection failed");
    return readable && executable ? 0 : 1;
}
