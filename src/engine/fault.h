#pragma once

#include <cstddef>
#include <cstdint>

namespace engine
{
inline constexpr std::size_t kFaultGprCount = 8;
inline constexpr unsigned kTrapFlagBit = 8U;
inline constexpr std::uint32_t kTrapFlag = 1U << kTrapFlagBit;

struct FaultRegisters
{
    std::uint32_t* gpr[kFaultGprCount];
    std::uint32_t* pc;
    std::uint32_t* flags;
};

enum class FaultKind
{
    Access,
    Trap,
    Step,
};

using FaultHandler = bool (*)(FaultKind kind, FaultRegisters& regs, std::uint32_t address);

bool InstallFaultHandler(FaultHandler handler);

}
