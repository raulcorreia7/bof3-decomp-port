#pragma once

#include <cstdint>

namespace bof3::dev {
struct FaultRegisters {
    std::uint32_t* gpr[8];
    std::uint32_t* pc;
    std::uint32_t* flags;
};

inline constexpr std::uint32_t kTrapFlag = 1U << 8;

enum class FaultKind {
    kAccess,
    kTrap,
    kStep,
};

using FaultHandler = bool (*)(FaultKind kind, FaultRegisters& regs, std::uint32_t address);

bool InstallFaultHandler(FaultHandler handler);

}
