#include "machine.h"

#include "app/overlay_registry.h"
#include "base/log.h"
#include "base/platform.h"
#include "game/images.h"
#include "game/interface.h"
#include "psx/address_space.h"
#include "psx/backend.h"
#include "psx/cd.h"
#include "psx/disc_source.h"
#include "psx/kernel.h"
#include "psx/psx_exe.h"

#include "program_loader.h"
#if BOF3_PTR32
#include "app/call_redirect.h"
#include "psx/memory.h"
#endif

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <span>
#include <string_view>

namespace bof3
{
namespace
{
constexpr int kCdVSyncChannel = 6;
constexpr std::size_t kPort1HighButtonsByte = 3;
const GameInterface* s_game = nullptr;

bool MapAddressSpace()
{
#if BOF3_PTR32
    constexpr std::uint32_t kPage = 0x1000U;
    return MapFixed(kRamBase, kRamSize, "main RAM") &&
           MapFixed(kScratchpadBase & ~(kPage - 1), kPage, "the scratchpad");
#else
    return true;
#endif
}

bool LoadExecutable(DiscSource& disc, std::string_view boot_exe)
{
    const auto file = disc.ReadFile(boot_exe);
    PsxExe exe{};
    if (!file || !MapAddressSpace() || !LoadPsxExe(*file, exe))
    {
        return false;
    }
    Log::Debug("game", "loaded \"{}\" ({} bytes) at 0x{:08X}, entry 0x{:08X}", boot_exe, exe.t_size,
               exe.t_addr, exe.pc0);
    return true;
}

void SetPads(const Pads& pads)
{
    constexpr char kDigitalPad = 0x41;
    constexpr int kButtonShift = 8;
    constexpr unsigned kByteMask = 0xFFU;
    std::array<char, kPadBufferSize> port1{};
    port1[1] = kDigitalPad;
    const unsigned mask = pads.port1;
    port1[2] = static_cast<char>((~mask) & kByteMask);
    port1[kPort1HighButtonsByte] = static_cast<char>((~(mask >> kButtonShift)) & kByteMask);
    SetPadBuffer(0, port1);
    std::array<char, kPadBufferSize> disconnected{};
    disconnected.fill(static_cast<char>(kByteMask));
    SetPadBuffer(1, disconnected);
}

void OnVSync()
{
    SetVSyncChannelCallback(kCdVSyncChannel, DeliverCdSectors);
    YieldAtVSync();
}

void RunGame()
{
    std::fill(s_game->bss_begin, s_game->bss_end, 0U);
    SeedKernelRam();
    s_game->entry();
}

std::uint8_t* HostAddress(std::uint32_t address, std::size_t size)
{
    if (address - kRamBase < kRamSize && size <= kRamBase + kRamSize - address)
    {
        return HostPointer(address);
    }
    if (address - kScratchpadBase < kScratchpadSize &&
        size <= kScratchpadBase + kScratchpadSize - address)
    {
        return HostPointer(address);
    }
    return nullptr;
}

}

#if BOF3_PTR32
Machine::Machine() : m_overlays{generated::kProgramImages, SetExecutable} {}
#else
Machine::Machine() : m_overlays{generated::kProgramImages, nullptr} {}
#endif

std::unique_ptr<Machine> Machine::Boot(DiscSource& disc, ExitFn on_exit)
{
    const GameInterface* game = bof3_game_api();
    if (game == nullptr || game->abi_version != BOF3_GAME_API_VERSION)
    {
        Log::Error("game", "incompatible game interface ABI");
        return nullptr;
    }
    s_game = game;
    if (!LoadExecutable(disc, game->boot_exe))
    {
        return nullptr;
    }
    disc.BindSlotLbas({game->emi_slot_lbas, game->emi_slot_count});
    std::unique_ptr<Machine> machine{new Machine()};
    ResolveDiscImages(machine->m_overlays, disc);
    if (!InstallProgramLoader(machine->m_overlays, *game) || !AttachDisc(disc))
    {
        return nullptr;
    }
#if BOF3_PTR32
    if (!InstallCallRedirect(machine->m_overlays, on_exit))
    {
        Log::Error("game",
                   "cannot install the call redirect on this platform; the game cannot run here");
        return nullptr;
    }
#else
    (void)on_exit;
#endif
    if (!StartGame(RunGame))
    {
        Log::Error("game", "cannot create the game's stack; free some memory and start again");
        return nullptr;
    }
    SetVSyncHook(OnVSync);
    return machine;
}

Frame Machine::RunFrame(const Pads& pads)
{
    if (!m_running)
    {
        return {.number = m_frame, .running = false};
    }
    SetPads(pads);
    m_running = ResumeGame();
    if (m_running)
    {
        ++m_frame;
    }
    return {.number = m_frame, .running = m_running};
}

bool Machine::Read(std::uint32_t address, std::span<std::uint8_t> out)
{
    const std::uint8_t* from = HostAddress(address, out.size());
    if (from == nullptr)
    {
        return false;
    }
    std::memcpy(out.data(), from, out.size());
    return true;
}

bool Machine::Write(std::uint32_t address, std::span<const std::uint8_t> in)
{
    std::uint8_t* to = HostAddress(address, in.size());
    if (to == nullptr)
    {
        return false;
    }
    std::memcpy(to, in.data(), in.size());
    return true;
}

std::span<const ProgramImage> Machine::Functions()
{
    return generated::kProgramImages;
}

}
