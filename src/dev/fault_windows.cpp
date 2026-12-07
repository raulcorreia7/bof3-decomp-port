// Windows x86: a vectored exception handler (DEP makes calls into RAM fault).
#include <cstdint>

#define WIN32_LEAN_AND_MEAN
#include "dev/fault.h"

#include <windows.h>

namespace bof3::dev {

namespace {

FaultHandler g_handler;

LONG CALLBACK OnException(EXCEPTION_POINTERS* info) {
    EXCEPTION_RECORD* rec = info->ExceptionRecord;
    const bool trap = rec->ExceptionCode == EXCEPTION_BREAKPOINT;
    const bool step = rec->ExceptionCode == EXCEPTION_SINGLE_STEP;
    const bool access =
        rec->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && rec->NumberParameters >= 2;
    if (!g_handler || !(trap || step || access)) {
        return EXCEPTION_CONTINUE_SEARCH;
    }
    CONTEXT* c = info->ContextRecord;
    FaultRegisters regs{
        {reinterpret_cast<std::uint32_t*>(&c->Eax), reinterpret_cast<std::uint32_t*>(&c->Ecx),
         reinterpret_cast<std::uint32_t*>(&c->Edx), reinterpret_cast<std::uint32_t*>(&c->Ebx),
         reinterpret_cast<std::uint32_t*>(&c->Esp), reinterpret_cast<std::uint32_t*>(&c->Ebp),
         reinterpret_cast<std::uint32_t*>(&c->Esi), reinterpret_cast<std::uint32_t*>(&c->Edi)},
        reinterpret_cast<std::uint32_t*>(&c->Eip),
        reinterpret_cast<std::uint32_t*>(&c->EFlags)};
    FaultKind kind = FaultKind::kAccess;
    std::uintptr_t address = rec->ExceptionInformation[1];
    if (step) {
        kind = FaultKind::kStep;
        address = c->Eip;
    } else if (trap) {
        kind = FaultKind::kTrap;
        address = reinterpret_cast<std::uintptr_t>(rec->ExceptionAddress);
    }
    return g_handler(kind, regs, static_cast<std::uint32_t>(address)) ? EXCEPTION_CONTINUE_EXECUTION
                                                                      : EXCEPTION_CONTINUE_SEARCH;
}

}  // namespace

bool InstallFaultHandler(FaultHandler handler) {
    g_handler = handler;
    return AddVectoredExceptionHandler(1, OnException) != nullptr;
}

}  // namespace bof3::dev
