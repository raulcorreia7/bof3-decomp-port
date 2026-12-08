#pragma once

#include "psx/arena.h"
#include "psx/cd.h"
#include "psx/cd_xa.h"
#include "psx/gfx_arena.h"
#include "psx/memcard.h"
#include "psx/spu.h"
#include "psx/vsync.h"

#include <cstdint>
#include <span>
#include <vector>

namespace psx
{

struct Console
{
    Console();

    void Init();
    void SoftReset();
    void Shutdown();

    [[nodiscard]] bool CaptureSpuSnapshot(std::vector<std::uint8_t>& out) const;
    [[nodiscard]] bool RestoreSpuSnapshot(std::span<const std::uint8_t> in);
    [[nodiscard]] bool CaptureCdSnapshot(std::vector<std::uint8_t>& out) const;
    [[nodiscard]] bool RestoreCdSnapshot(std::span<const std::uint8_t> in);
    [[nodiscard]] bool CaptureVSyncSnapshot(std::vector<std::uint8_t>& out) const;
    [[nodiscard]] bool RestoreVSyncSnapshot(std::span<const std::uint8_t> in);
    [[nodiscard]] bool CaptureMemCardSnapshot(std::vector<std::uint8_t>& out);
    [[nodiscard]] bool RestoreMemCardSnapshot(std::span<const std::uint8_t> in);
    [[nodiscard]] bool CaptureArenasSnapshot(std::vector<std::uint8_t>& out) const;
    [[nodiscard]] bool RestoreArenasSnapshot(std::span<const std::uint8_t> in);
    [[nodiscard]] bool CaptureGfxArenaSnapshot(std::vector<std::uint8_t>& out) const;
    [[nodiscard]] bool RestoreGfxArenaSnapshot(std::span<const std::uint8_t> in);

    Spu spu{};
    XaDecoder xa{};
    CdDrive cd{};
    MemoryCards memcards{};
    EventKernel events{};
    MemoryArenas arenas{};
    GfxPacketArena gfx_arena{};
};

// Single process-wide C-ABI binding pointer used by PsyQ extern "C" shims.
// Returns a lazily-initialized default Console if none was explicitly bound.
[[nodiscard]] Console* ActiveConsole();
Console* SetActiveConsole(Console* console) noexcept;

} // namespace psx
