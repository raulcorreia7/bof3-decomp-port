// The fault and trap diagnostics: an unserved call named with its caller, a call into a
// window loaded since the last refresh installed and resumed, low-pointer reads served.
#include "dev/call_redirect.h"

#include "core/address_space.h"
#include "core/overlay_registry.h"
#include "dev/difftest.h"
#include "dev/fault.h"

#include "x86_operand.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <span>

#if defined(__linux__)
#include <dlfcn.h>
#endif

namespace bof3 {

namespace {

constexpr int kUnservedExitStatus = 3;
constexpr int kFaultExitStatus = 4;
constexpr std::size_t kMaxLoggedLowReads = 64;
constexpr std::size_t kMessageSize = 256;

// The diagnostics' state: one per process, as the fault handler is.
struct Redirect {
    OverlayRegistry* registry = nullptr;
    void (*on_exit)(int status, const char* what) = nullptr;
    std::size_t fallback_hits = 0;
    std::array<std::uint32_t, kMaxLoggedLowReads> logged_low_reads{};
    std::size_t logged_low_read_count = 0;
};

Redirect g_redirect;

// The low access being stepped on this thread: its base register and that register's value.
struct LowAccess {
    int reg = dev::kNoBaseRegister;
    std::uint32_t low = 0;
    std::uint32_t flags = 0;
};

thread_local LowAccess g_low_access;

using Message = std::array<char, kMessageSize>;

[[noreturn]] void End(int status, const char* what) {
    std::fprintf(stderr, "bof3: %s\n", what);
    if (g_redirect.on_exit) {
        g_redirect.on_exit(status, what);
    }
    std::fflush(nullptr);
    std::_Exit(status);
}

[[noreturn]] void Unserved(const Message& what, std::uint32_t address, std::uint32_t caller) {
    std::array<char, 2 * kMessageSize> line{};
    std::snprintf(line.data(), line.size(), "%s (at 0x%08X, called from host 0x%08X)", what.data(),
                  address, caller);
    End(kUnservedExitStatus, line.data());
}

// The return address a call left on the stack.
std::uint32_t Caller(const dev::FaultRegisters& regs) {
    const std::uint32_t esp = *regs.gpr[dev::kEsp];
    return *reinterpret_cast<const std::uint32_t*>(static_cast<std::uintptr_t>(esp));
}

// One line per instruction that read through a low pointer, the first time it does.
void LogLowRead(std::uint32_t address, std::uint32_t pc) {
    const auto logged =
        std::span(g_redirect.logged_low_reads).first(g_redirect.logged_low_read_count);
    if (std::ranges::find(logged, pc) != logged.end() ||
        g_redirect.logged_low_read_count == kMaxLoggedLowReads) {
        return;
    }

    g_redirect.logged_low_reads[g_redirect.logged_low_read_count++] = pc;
    std::fprintf(stderr, "bof3: low-RAM access 0x%08X at host 0x%08X, served from KSEG0\n", address,
                 pc);
}

// The PS1 mirrors its RAM at 0x00000000 (KUSEG) and 0x80000000 (KSEG0); the host cannot
// map the low copy (retail reads through null pointers that point at kernel RAM on the
// console). The access runs once against the KSEG0 copy: the base register moves there for
// one instruction (the trap flag stops after it) and then gets its value back, unless the
// instruction wrote that register itself.
bool BeginLowAccess(dev::FaultRegisters& regs, std::uint32_t address) {
    if (address >= kRamSize || g_low_access.reg != dev::kNoBaseRegister) {
        return false;
    }

    const int reg = dev::BaseRegister(HostPointer(*regs.pc));
    if (reg == dev::kNoBaseRegister || reg == dev::kEsp || *regs.gpr[reg] >= kRamSize) {
        return false;
    }

    g_low_access = {.reg = reg, .low = *regs.gpr[reg], .flags = *regs.flags};
    *regs.gpr[reg] |= kRamBase;
    *regs.flags |= dev::kTrapFlag;
    LogLowRead(address, *regs.pc);
    return true;
}

bool EndLowAccess(dev::FaultRegisters& regs) {
    if (g_low_access.reg == dev::kNoBaseRegister) {
        return false;
    }

    std::uint32_t& base = *regs.gpr[g_low_access.reg];
    if (base == (g_low_access.low | kRamBase)) {
        base = g_low_access.low;
    }
    *regs.flags = (*regs.flags & ~dev::kTrapFlag) | (g_low_access.flags & dev::kTrapFlag);
    g_low_access.reg = dev::kNoBaseRegister;
    return true;
}

Message DescribeUnservedCall(const ImageFunction* function) {
    Message what{};
    if (!function) {
        std::snprintf(what.data(), what.size(),
                      "the game called code no program image has at that address");
    } else if (!function->HasBody()) {
        std::snprintf(what.data(), what.size(),
                      "the game called %s, which has no native body yet (its unit does not build)",
                      function->name);
    } else {
        std::snprintf(what.data(), what.size(),
                      "the game called %s, but its image is not complete in RAM", function->name);
    }
    return what;
}

bool OnCallIntoRam(dev::FaultRegisters& regs, std::uint32_t pc) {
    OverlayRegistry& registry = *g_redirect.registry;
    registry.Refresh();

    const ImageFunction* function = registry.FunctionAt(pc);
    if (function && registry.InstalledFunctionCovering(pc, nullptr) == function) {
        ++g_redirect.fallback_hits;
        return true;  // resume at pc: the thunk is there now
    }
    Unserved(DescribeUnservedCall(function), pc, Caller(regs));
}

bool OnTrap(dev::FaultRegisters& regs, std::uint32_t address) {
    const ProgramImage* image = nullptr;
    const ImageFunction* function = g_redirect.registry->InstalledFunctionCovering(address, &image);
    if (!function) {
        return false;  // not one of ours
    }

    Message what{};
    if (address == function->address) {
        std::snprintf(what.data(), what.size(),
                      "the game called %s (%s), which has no native body yet", function->name,
                      image->name);
    } else {
        std::snprintf(what.data(), what.size(), "the game jumped into the middle of %s+0x%X (%s)",
                      function->name, address - function->address, image->name);
    }
    Unserved(what, address, Caller(regs));
}

bool OnFault(dev::FaultKind kind, dev::FaultRegisters& regs, std::uint32_t address) {
    if (kind == dev::FaultKind::kStep) {
        return EndLowAccess(regs);
    }
    if (kind == dev::FaultKind::kTrap) {
        return dev::OnDiffTrap(regs, address) || OnTrap(regs, address);
    }

    const std::uint32_t pc = *regs.pc;
    if (InRam(pc)) {
        return OnCallIntoRam(regs, pc);
    }
    if (BeginLowAccess(regs, address)) {
        return true;
    }

    Message what{};
    const char* module = "";
    std::uintptr_t offset = pc;
#if defined(__linux__)
    Dl_info info{};
    if (dladdr(reinterpret_cast<void*>(static_cast<std::uintptr_t>(pc)), &info) != 0 &&
        info.dli_fname) {
        module = info.dli_fname;
        offset = pc - reinterpret_cast<std::uintptr_t>(info.dli_fbase);
    }
#endif
    std::snprintf(what.data(), what.size(), "memory fault at 0x%08X (host pc 0x%08X, %s+0x%X)",
                  address, pc, module, static_cast<unsigned>(offset));
    End(kFaultExitStatus, what.data());
}

}  // namespace

bool InstallCallRedirect(OverlayRegistry& registry, void (*on_exit)(int status, const char* what)) {
    g_redirect.registry = &registry;
    g_redirect.on_exit = on_exit;
    return dev::InstallFaultHandler(OnFault);
}

std::size_t LowReadSites() {
    return g_redirect.logged_low_read_count;
}

std::size_t FallbackHits() {
    return g_redirect.fallback_hits;
}

}  // namespace bof3
