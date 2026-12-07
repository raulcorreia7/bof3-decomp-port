#include "dev/difftest.h"

#include "core/call_hooks.h"
#include "dev/fault.h"

#include <array>
#include <cstdint>

namespace bof3::dev {
namespace {
constexpr int kEax = 0;
constexpr int kEsp = 4;
constexpr std::uint32_t kArgCount = 4;
constexpr std::uint32_t kWord = 4;

struct State {
    DiffCall call{};
    std::uint32_t entry = 0;
    std::uint8_t entry_byte = 0;
    std::uint32_t ret = 0;
    std::uint8_t ret_byte = 0;
    unsigned calls = 0;
    bool capturing = false;
};

State g_diff;

std::uint8_t* Code(std::uint32_t address) {
    return reinterpret_cast<std::uint8_t*>(static_cast<std::uintptr_t>(address));
}

std::uint32_t Word(std::uint32_t address) {
    return *reinterpret_cast<const std::uint32_t*>(static_cast<std::uintptr_t>(address));
}

std::uint8_t Arm(std::uint32_t address) {
    g_diff.call.set_executable(address, 1, true);
    const std::uint8_t replaced = *Code(address);
    *Code(address) = kTrapOpcode;
    return replaced;
}

void OnEntry(FaultRegisters& regs) {
    *Code(g_diff.entry) = g_diff.entry_byte;
    ++g_diff.calls;
    const std::uint32_t esp = *regs.gpr[kEsp];
    g_diff.capturing = g_diff.calls == g_diff.call.nth;
    if (g_diff.capturing) {
        std::array<std::uint32_t, kArgCount> args{};
        for (std::uint32_t i = 0; i < kArgCount; ++i) {
            args[i] = Word(esp + (kWord * (i + 1)));
        }
        g_diff.call.on_entry(args);
    }
    g_diff.ret = Word(esp);
    g_diff.ret_byte = Arm(g_diff.ret);
}

void OnReturn(FaultRegisters& regs) {
    *Code(g_diff.ret) = g_diff.ret_byte;
    g_diff.ret = 0;
    if (g_diff.capturing) {
        g_diff.call.on_return(*regs.gpr[kEax]);
        return;
    }
    g_diff.entry_byte = Arm(g_diff.entry);
}

}

bool ArmDiff(const DiffCall& call) {
    g_diff.call = call;
    g_diff.entry = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(call.native));
    if (!call.set_executable(g_diff.entry, 1, true)) {
        return false;
    }
    g_diff.entry_byte = Arm(g_diff.entry);
    return true;
}

bool OnDiffTrap(FaultRegisters& regs, std::uint32_t address) {
    if (g_diff.entry == 0) {
        return false;
    }
    if (address == g_diff.entry && *Code(address) == kTrapOpcode) {
        OnEntry(regs);
    } else if (g_diff.ret != 0 && address == g_diff.ret) {
        OnReturn(regs);
    } else {
        return false;
    }
    *regs.pc = address;
    return true;
}

}
