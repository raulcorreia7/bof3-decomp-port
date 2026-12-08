#include "engine/fault.h"

#include <cstdint>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

namespace engine
{
namespace
{
FaultHandler s_handler = nullptr;

LONG CALLBACK OnException(EXCEPTION_POINTERS* info)
{
    EXCEPTION_RECORD* rec = info->ExceptionRecord;
    const bool trap = rec->ExceptionCode == EXCEPTION_BREAKPOINT;
    const bool step = rec->ExceptionCode == EXCEPTION_SINGLE_STEP;
    const bool access =
        rec->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && rec->NumberParameters >= 2;
    if (s_handler == nullptr || !(trap || step || access))
    {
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
    FaultKind kind = FaultKind::Access;
    std::uintptr_t address = rec->ExceptionInformation[1];
    if (step)
    {
        kind = FaultKind::Step;
        address = c->Eip;
    }
    else if (trap)
    {
        kind = FaultKind::Trap;
        address = reinterpret_cast<std::uintptr_t>(rec->ExceptionAddress);
    }
    return s_handler(kind, regs, static_cast<std::uint32_t>(address)) ? EXCEPTION_CONTINUE_EXECUTION
                                                                      : EXCEPTION_CONTINUE_SEARCH;
}

}

bool InstallFaultHandler(FaultHandler handler)
{
    s_handler = handler;
    return AddVectoredExceptionHandler(1, OnException) != nullptr;
}

}
