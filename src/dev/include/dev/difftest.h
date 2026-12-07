#pragma once

#include <array>
#include <cstdint>

namespace bof3::dev {
struct DiffCall {
    const void* native;
    unsigned nth;
    bool (*set_executable)(std::uint32_t address, std::uint32_t size, bool executable);
    void (*on_entry)(const std::array<std::uint32_t, 4>& args);
    void (*on_return)(std::uint32_t result);
};

bool ArmDiff(const DiffCall& call);

struct FaultRegisters;

bool OnDiffTrap(FaultRegisters& regs, std::uint32_t address);

}
