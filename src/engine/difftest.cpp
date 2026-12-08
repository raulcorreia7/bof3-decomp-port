#include "engine/difftest.h"

#include "psx/call_hooks.h"

#include "engine/fault.h"

#include <array>
#include <cstdint>

namespace engine
{
namespace
{
constexpr int kEax = 0;
constexpr int kEsp = 4;
constexpr std::uint32_t kWord = 4;

struct DiffState
{
    DiffCall call{};
    std::uint32_t entry = 0;
    std::uint8_t entry_byte = 0;
    std::uint32_t ret = 0;
    std::uint8_t ret_byte = 0;
    unsigned calls = 0;
    bool capturing = false;
};

DiffState s_diff;

std::uint8_t* Code(std::uint32_t address)
{
    return reinterpret_cast<std::uint8_t*>(static_cast<std::uintptr_t>(address));
}

std::uint32_t Word(std::uint32_t address)
{
    return *reinterpret_cast<const std::uint32_t*>(static_cast<std::uintptr_t>(address));
}

std::uint8_t Arm(std::uint32_t address)
{
    s_diff.call.set_executable(address, 1, true);
    const std::uint8_t replaced = *Code(address);
    *Code(address) = psx::kTrapOpcode;
    return replaced;
}

void OnEntry(FaultRegisters& regs)
{
    *Code(s_diff.entry) = s_diff.entry_byte;
    ++s_diff.calls;
    const std::uint32_t esp = *regs.gpr[kEsp];
    s_diff.capturing = s_diff.calls == s_diff.call.nth;
    if (s_diff.capturing)
    {
        std::array<std::uint32_t, kDiffArgCount> args{};
        for (std::uint32_t i = 0; i < kDiffArgCount; ++i)
        {
            args[i] = Word(esp + (kWord * (i + 1)));
        }
        s_diff.call.on_entry(args);
    }
    s_diff.ret = Word(esp);
    s_diff.ret_byte = Arm(s_diff.ret);
}

void OnReturn(FaultRegisters& regs)
{
    *Code(s_diff.ret) = s_diff.ret_byte;
    s_diff.ret = 0;
    if (s_diff.capturing)
    {
        s_diff.call.on_return(*regs.gpr[kEax]);
        return;
    }
    s_diff.entry_byte = Arm(s_diff.entry);
}

}

bool ArmDiff(const DiffCall& call)
{
    s_diff.call = call;
    s_diff.entry = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(call.native));
    if (!call.set_executable(s_diff.entry, 1, true))
    {
        return false;
    }
    s_diff.entry_byte = Arm(s_diff.entry);
    return true;
}

bool OnDiffTrap(FaultRegisters& regs, std::uint32_t address)
{
    if (s_diff.entry == 0)
    {
        return false;
    }
    if (address == s_diff.entry && *Code(address) == psx::kTrapOpcode)
    {
        OnEntry(regs);
    }
    else if (s_diff.ret != 0 && address == s_diff.ret)
    {
        OnReturn(regs);
    }
    else
    {
        return false;
    }
    *regs.pc = address;
    return true;
}

}
