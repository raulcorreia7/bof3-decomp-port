#pragma once

#include <cstdint>
#include <span>

namespace bof3 {
class OverlayRegistry;

bool InstallCallRedirect(OverlayRegistry& registry, void (*on_exit)(int status, const char* what));

struct LowRead {
    std::uint32_t host_pc;
    std::uint32_t address;
    unsigned long hits;
};

std::span<const LowRead> LowReads();

}
