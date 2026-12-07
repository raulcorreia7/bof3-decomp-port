#include "dev/call_redirect.h"

#include "core/address_space.h"
#include "core/log.h"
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

struct Redirect {
    OverlayRegistry* registry = nullptr;
    void (*on_exit)(int status, const char* what) = nullptr;
    std::array<LowRead, kMaxLoggedLowReads> low_reads{};
    std::size_t low_read_count = 0;
};

Redirect g_redirect;

struct LowAccess {
    int reg = dev::kNoBaseRegister;
    std::uint32_t low = 0;
    std::uint32_t flags = 0;
};

thread_local LowAccess g_low_access;

using Message = std::array<char, kMessageSize>;

[[noreturn]] void End(int status, const char* what) {
    Log::Error("game", "{}", what);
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

std::uint32_t Caller(const dev::FaultRegisters& regs) {
    const std::uint32_t esp = *regs.gpr[dev::kEsp];
    return *reinterpret_cast<const std::uint32_t*>(static_cast<std::uintptr_t>(esp));
}

void LogLowRead(std::uint32_t address, std::uint32_t pc) {
    const auto logged = std::span(g_redirect.low_reads).first(g_redirect.low_read_count);
    const auto site = std::ranges::find(logged, pc, &LowRead::host_pc);
    if (site != logged.end()) {
        ++site->hits;
        return;
    }
    if (g_redirect.low_read_count == kMaxLoggedLowReads) {
        return;
    }

    g_redirect.low_reads[g_redirect.low_read_count++] = {
        .host_pc = pc, .address = address, .hits = 1};
    Log::Debug(
        "game",
        "low memory access at 0x{:08X} from host address 0x{:08X} was served from the KSEG0 mirror",
        address, pc);
}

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

[[noreturn]] void OnCallIntoRam(dev::FaultRegisters& regs, std::uint32_t pc) {
    Unserved(DescribeUnservedCall(g_redirect.registry->FunctionAt(pc)), pc, Caller(regs));
}

bool OnTrap(dev::FaultRegisters& regs, std::uint32_t address) {
    const ProgramImage* image = nullptr;
    const ImageFunction* function = g_redirect.registry->InstalledFunctionCovering(address, &image);
    if (!function) {
        return false;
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
        OnCallIntoRam(regs, pc);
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

}

bool InstallCallRedirect(OverlayRegistry& registry, void (*on_exit)(int status, const char* what)) {
    g_redirect.registry = &registry;
    g_redirect.on_exit = on_exit;
    return dev::InstallFaultHandler(OnFault);
}

std::span<const LowRead> LowReads() {
    return std::span(g_redirect.low_reads).first(g_redirect.low_read_count);
}

}
