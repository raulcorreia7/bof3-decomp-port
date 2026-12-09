#pragma once

#include "psx/arena.h"
#include "psx/cd.h"
#include "psx/cd_xa.h"
#include "psx/memcard.h"
#include "psx/spu.h"
#include "psx/vsync.h"

namespace psx
{

struct Console
{
    Console();

    void Init();
    void SoftReset();
    void Shutdown();

    Spu spu{};
    XaDecoder xa{};
    CdDrive cd{};
    MemoryCards memcards{};
    EventKernel events{};
    MemoryArenas arenas{};
};

[[nodiscard]] bool HasActiveConsole() noexcept;
[[nodiscard]] Console* ActiveConsole();
Console* SetActiveConsole(Console* console) noexcept;

}
