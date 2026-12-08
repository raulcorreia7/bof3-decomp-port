#pragma once

#include <cstdint>
#include <span>

namespace engine
{
class OverlayRegistry;

bool InstallCallRedirect(OverlayRegistry& registry, void (*on_exit)(int status, const char* what));

struct LowRead
{
    std::uint32_t host_pc;
    std::uint32_t address;
    std::uint64_t hits;
};

std::span<const LowRead> LowReads();

}
