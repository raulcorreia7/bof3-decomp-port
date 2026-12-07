#include "core/address_space.h"
#include "os/memory.h"

#include <cstdint>
#include <cstdio>

int main() {
    constexpr std::uint32_t kPage = 0x1000U;
    constexpr std::uint32_t kPattern = 0x5A5AA5A5U;
    const std::uint32_t scratchpad = bof3::kScratchpadBase & ~(kPage - 1);
    if (!bof3::os::MapFixed(bof3::kRamBase, bof3::kRamSize, "main RAM") ||
        !bof3::os::MapFixed(scratchpad, kPage, "the scratchpad")) {
        std::printf("map test: FAIL: the fixed mappings are not available\n");
        return 1;
    }

    auto* ram_end = bof3::HostPointer(bof3::kRamBase + bof3::kRamSize - sizeof(kPattern));
    auto* pad = bof3::HostPointer(bof3::kScratchpadBase);
    *reinterpret_cast<volatile std::uint32_t*>(ram_end) = kPattern;
    *reinterpret_cast<volatile std::uint32_t*>(pad) = kPattern;
    const bool readable = *reinterpret_cast<volatile std::uint32_t*>(ram_end) == kPattern &&
                          *reinterpret_cast<volatile std::uint32_t*>(pad) == kPattern;
    const bool executable = bof3::os::SetExecutable(bof3::kRamBase, kPage, true) &&
                            bof3::os::SetExecutable(bof3::kRamBase, kPage, false);
    std::printf("map test: %s: RAM at 0x%08X and the scratchpad at 0x%08X%s\n",
                readable && executable ? "ok" : "FAIL", bof3::kRamBase, scratchpad,
                executable ? "" : "; page protection failed");
    return readable && executable ? 0 : 1;
}
