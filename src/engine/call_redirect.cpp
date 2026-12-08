#include "engine/call_redirect.h"

#include "psx/address_space.h"

#include "core/log.h"
#include "engine/difftest.h"
#include "engine/fault.h"
#include "engine/images.h"
#include "engine/overlay_registry.h"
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

namespace engine
{
namespace
{
constexpr int kUnservedExitStatus = 3;
constexpr int kFaultExitStatus = 4;
constexpr std::size_t kMaxLoggedLowReads = 64;
constexpr std::size_t kMessageSize = 256;

struct Redirect
{
    OverlayRegistry* registry = nullptr;
    void (*on_exit)(int status, const char* what) = nullptr;
    std::array<LowRead, kMaxLoggedLowReads> low_reads{};
    std::size_t low_read_count = 0;
};

Redirect s_redirect;

struct LowAccess
{
    int reg = kNoBaseRegister;
    std::uint32_t low = 0;
    std::uint32_t flags = 0;
};

thread_local LowAccess s_low_access;

using Message = std::array<char, kMessageSize>;

[[noreturn]] void End(int status, const char* what)
{
    core::Log::Error("game", "{}", what);
    if (s_redirect.on_exit != nullptr)
    {
        s_redirect.on_exit(status, what);
    }
    std::fflush(nullptr);
    std::_Exit(status);
}

[[noreturn]] void Unserved(const Message& what, std::uint32_t address, std::uint32_t caller)
{
    std::array<char, 2 * kMessageSize> line{};
    std::snprintf(line.data(), line.size(), "%s (at 0x%08X, called from host 0x%08X)", what.data(),
                  address, caller);
    End(kUnservedExitStatus, line.data());
}

std::uint32_t Caller(const FaultRegisters& regs)
{
    const std::uint32_t esp = *regs.gpr[kEsp];
    return *reinterpret_cast<const std::uint32_t*>(static_cast<std::uintptr_t>(esp));
}

void LogLowRead(std::uint32_t address, std::uint32_t pc)
{
    const auto logged = std::span(s_redirect.low_reads).first(s_redirect.low_read_count);
    const auto site = std::ranges::find(logged, pc, &LowRead::host_pc);
    if (site != logged.end())
    {
        ++site->hits;
        return;
    }
    if (s_redirect.low_read_count == kMaxLoggedLowReads)
    {
        return;
    }

    s_redirect.low_reads[s_redirect.low_read_count++] = {
        .host_pc = pc, .address = address, .hits = 1};
    core::Log::Debug(
        "game",
        "low memory access at 0x{:08X} from host address 0x{:08X} was served from the KSEG0 mirror",
        address, pc);
}

bool BeginLowAccess(FaultRegisters& regs, std::uint32_t address)
{
    if (address >= psx::kRamSize || s_low_access.reg != kNoBaseRegister)
    {
        return false;
    }

    const int reg = BaseRegister(psx::HostPointer(*regs.pc));
    if (reg == kNoBaseRegister || reg == kEsp || *regs.gpr[reg] >= psx::kRamSize)
    {
        return false;
    }

    s_low_access = {.reg = reg, .low = *regs.gpr[reg], .flags = *regs.flags};
    *regs.gpr[reg] |= psx::kRamBase;
    *regs.flags |= kTrapFlag;
    LogLowRead(address, *regs.pc);
    return true;
}

bool EndLowAccess(FaultRegisters& regs)
{
    if (s_low_access.reg == kNoBaseRegister)
    {
        return false;
    }

    std::uint32_t& base = *regs.gpr[s_low_access.reg];
    if (base == (s_low_access.low | psx::kRamBase))
    {
        base = s_low_access.low;
    }
    *regs.flags = (*regs.flags & ~kTrapFlag) | (s_low_access.flags & kTrapFlag);
    s_low_access.reg = kNoBaseRegister;
    return true;
}

Message DescribeUnservedCall(const ImageFunction* function)
{
    Message what{};
    if (function == nullptr)
    {
        std::snprintf(what.data(), what.size(),
                      "the game called code no program image has at that address");
    }
    else if (!function->HasBody())
    {
        std::snprintf(what.data(), what.size(),
                      "the game called %s, which has no native body yet (its unit does not build)",
                      function->name);
    }
    else
    {
        std::snprintf(what.data(), what.size(),
                      "the game called %s, but its image is not complete in RAM", function->name);
    }
    return what;
}

[[noreturn]] void OnCallIntoRam(FaultRegisters& regs, std::uint32_t pc)
{
    Unserved(DescribeUnservedCall(s_redirect.registry->FunctionAt(pc)), pc, Caller(regs));
}

bool OnTrap(FaultRegisters& regs, std::uint32_t address)
{
    const ProgramImage* image = nullptr;
    const ImageFunction* function = s_redirect.registry->InstalledFunctionCovering(address, &image);
    if (function == nullptr)
    {
        return false;
    }

    Message what{};
    if (address == function->address)
    {
        std::snprintf(what.data(), what.size(),
                      "the game called %s (%s), which has no native body yet", function->name,
                      image->name);
    }
    else
    {
        std::snprintf(what.data(), what.size(), "the game jumped into the middle of %s+0x%X (%s)",
                      function->name, address - function->address, image->name);
    }
    Unserved(what, address, Caller(regs));
}

bool OnFault(FaultKind kind, FaultRegisters& regs, std::uint32_t address)
{
    if (kind == FaultKind::Step)
    {
        return EndLowAccess(regs);
    }
    if (kind == FaultKind::Trap)
    {
        return OnDiffTrap(regs, address) || OnTrap(regs, address);
    }

    const std::uint32_t pc = *regs.pc;
    if (psx::InRam(pc))
    {
        OnCallIntoRam(regs, pc);
    }
    if (BeginLowAccess(regs, address))
    {
        return true;
    }

    Message what{};
    const char* module = "";
    std::uintptr_t offset = pc;
#if defined(__linux__)
    Dl_info info{};
    if (dladdr(reinterpret_cast<void*>(static_cast<std::uintptr_t>(pc)), &info) != 0 &&
        info.dli_fname != nullptr)
    {
        module = info.dli_fname;
        offset = pc - reinterpret_cast<std::uintptr_t>(info.dli_fbase);
    }
#endif
    std::snprintf(what.data(), what.size(), "memory fault at 0x%08X (host pc 0x%08X, %s+0x%X)",
                  address, pc, module, static_cast<unsigned>(offset));
    End(kFaultExitStatus, what.data());
}

}

bool InstallCallRedirect(OverlayRegistry& registry, void (*on_exit)(int status, const char* what))
{
    s_redirect.registry = &registry;
    s_redirect.on_exit = on_exit;
    return InstallFaultHandler(OnFault);
}

std::span<const LowRead> LowReads()
{
    return std::span(s_redirect.low_reads).first(s_redirect.low_read_count);
}

}
