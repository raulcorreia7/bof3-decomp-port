// The fault and trap hook behind the development diagnostics (call_redirect.h): one file per
// OS (fault_posix.cpp, fault_windows.cpp). Release builds of the port need none of it once
// every call reaches an installed image (see docs/architecture.md).
#pragma once

#include <cstdint>

namespace bof3::dev {

// The x86 registers a fault handler may read and change, in ModRM order
// (eax, ecx, edx, ebx, esp, ebp, esi, edi), the faulting instruction and the flags.
struct FaultRegisters {
    std::uint32_t* gpr[8];
    std::uint32_t* pc;
    std::uint32_t* flags;
};

inline constexpr std::uint32_t kTrapFlag = 1U << 8;  // EFLAGS.TF: trap after one instruction

enum class FaultKind {
    kAccess,  // a read, write or execute the mapping does not allow; `address` is the target
    kTrap,  // a trap opcode ran; `address` is the opcode's own address
    kStep,  // one instruction ran under kTrapFlag; `address` is the next instruction
};

// Returns true when it changed the registers so the program can resume.
using FaultHandler = bool (*)(FaultKind kind, FaultRegisters& regs, std::uint32_t address);

// Installs `handler` for access violations and traps. Faults it declines crash as usual.
bool InstallFaultHandler(FaultHandler handler);

}  // namespace bof3::dev
