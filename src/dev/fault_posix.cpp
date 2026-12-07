// POSIX x86: SIGSEGV and SIGTRAP, the registers read and written through the ucontext.
#include "dev/fault.h"

#include <array>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <ucontext.h>  // IWYU pragma: keep

namespace bof3::dev {

namespace {

constexpr std::size_t kAltStackSize = 64 * 1024;

FaultHandler g_handler;
struct sigaction g_previous_segv;
struct sigaction g_previous_trap;

FaultRegisters Registers(ucontext_t& context) {
    static_assert(sizeof(greg_t) == sizeof(std::uint32_t), "a 32-bit host");
    auto* gregs = context.uc_mcontext.gregs;
    const auto reg = [gregs](int index) { return reinterpret_cast<std::uint32_t*>(&gregs[index]); };
    return {
        .gpr = {reg(REG_EAX), reg(REG_ECX), reg(REG_EDX), reg(REG_EBX), reg(REG_ESP), reg(REG_EBP),
                reg(REG_ESI), reg(REG_EDI)},
        .pc = reg(REG_EIP),
        .flags = reg(REG_EFL),
    };
}

// Hands a fault the port declines to the handler that was there before, or to the default.
void ChainToPrevious(int sig, siginfo_t* info, void* context) {
    const struct sigaction& previous = sig == SIGTRAP ? g_previous_trap : g_previous_segv;
    if ((previous.sa_flags & SA_SIGINFO) != 0 && previous.sa_sigaction != nullptr) {
        previous.sa_sigaction(sig, info, context);
        return;
    }
    const bool has_handler = (previous.sa_flags & SA_SIGINFO) == 0 &&
                             previous.sa_handler != SIG_DFL && previous.sa_handler != SIG_IGN &&
                             previous.sa_handler != nullptr;
    if (has_handler) {
        previous.sa_handler(sig);
        return;
    }
    std::signal(sig, SIG_DFL);  // re-raised on return: the default crash
}

void OnSignal(int sig, siginfo_t* info, void* context) {
    FaultRegisters regs = Registers(*static_cast<ucontext_t*>(context));
    const bool step = sig == SIGTRAP && info->si_code == TRAP_TRACE;
    const bool trap = sig == SIGTRAP && !step;

    // After int3 the pc is past the opcode; after a step it is the next instruction.
    FaultKind kind = FaultKind::kAccess;
    auto address = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(info->si_addr));
    if (step) {
        kind = FaultKind::kStep;
        address = *regs.pc;
    } else if (trap) {
        kind = FaultKind::kTrap;
        address = *regs.pc - 1;
    }
    if (g_handler && g_handler(kind, regs, address)) {
        return;
    }
    ChainToPrevious(sig, info, context);
}

}  // namespace

bool InstallFaultHandler(FaultHandler handler) {
    static std::array<char, kAltStackSize> alt_stack;
    stack_t stack{};
    stack.ss_sp = alt_stack.data();
    stack.ss_size = alt_stack.size();
    sigaltstack(&stack, nullptr);

    g_handler = handler;
    struct sigaction action{};
    action.sa_sigaction = OnSignal;
    action.sa_flags = SA_SIGINFO | SA_ONSTACK | SA_NODEFER;
    sigemptyset(&action.sa_mask);
    return sigaction(SIGSEGV, &action, &g_previous_segv) == 0 &&
           sigaction(SIGTRAP, &action, &g_previous_trap) == 0;
}

}  // namespace bof3::dev
