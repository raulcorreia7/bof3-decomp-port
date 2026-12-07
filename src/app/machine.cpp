#include "machine.h"

#include "core/address_space.h"
#include "core/log.h"
#include "core/overlay_registry.h"
#include "core/psx_exe.h"
#if UINTPTR_MAX == 0xFFFFFFFFu
#include "dev/call_redirect.h"
#include "os/memory.h"
#endif
#include "disc/disc_source.h"
#include "game/images.h"
#include "sdk/cd.h"
#include "sdk/kernel.h"

#include "program_loader.h"
#include <psyz/input.h>
#include <psyz/system.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <span>
#include <string_view>

extern "C" {
extern std::uint32_t g_SysStartupReturn;
extern std::uint32_t D_80190C60;
extern const std::uint32_t g_EmiSlotLbas[];
void SYS_Main(void);
void* VSyncCallbacks(int ch, void (*f)());
}

namespace bof3 {
namespace {
constexpr std::string_view kExePath = "SLUS_004.22";
constexpr std::size_t kEmiSlotCount = 887;
constexpr int kCdVSyncChannel = 6;

bool MapAddressSpace() {
#if UINTPTR_MAX == 0xFFFFFFFFu
    constexpr std::uint32_t kPage = 0x1000U;
    return os::MapFixed(kRamBase, kRamSize, "main RAM") &&
           os::MapFixed(kScratchpadBase & ~(kPage - 1), kPage, "the scratchpad");
#else
    return true;
#endif
}

bool LoadExecutable(DiscSource& disc) {
    const auto file = disc.ReadFile(kExePath);
    PsxExe exe{};
    if (!file || !MapAddressSpace() || !LoadPsxExe(*file, exe)) {
        return false;
    }
    Log::Debug("game", "loaded \"{}\" ({} bytes) at 0x{:08X}, entry 0x{:08X}", kExePath, exe.t_size,
               exe.t_addr, exe.pc0);
    return true;
}

void SetPads(const Pads& pads) {
    constexpr char kDigitalPad = 0x41;
    constexpr int kButtonShift = 8;
    constexpr unsigned kByteMask = 0xFFU;
    std::array<char, PSYZ_PAD_BUF_LEN> port1{};
    port1[1] = kDigitalPad;
    port1[2] = static_cast<char>(~pads.port1 & kByteMask);
    port1[3] = static_cast<char>(~(pads.port1 >> kButtonShift) & kByteMask);
    Psyz_PadsSet(0, port1.data(), static_cast<int>(port1.size()));
    std::array<char, PSYZ_PAD_BUF_LEN> disconnected{};
    disconnected.fill(static_cast<char>(kByteMask));
    Psyz_PadsSet(1, disconnected.data(), static_cast<int>(disconnected.size()));
}

void OnVSync() {
    VSyncCallbacks(kCdVSyncChannel, DeliverCdSectors);
    YieldAtVSync();
}

void RunGame() {
    std::fill(&g_SysStartupReturn, &D_80190C60, 0U);
    SeedKernelRam();
    SYS_Main();
}

std::uint8_t* HostAddress(std::uint32_t address, std::size_t size) {
    if (address - kRamBase < kRamSize && size <= kRamBase + kRamSize - address) {
        return HostPointer(address);
    }
    if (address - kScratchpadBase < kScratchpadSize &&
        size <= kScratchpadBase + kScratchpadSize - address) {
        return HostPointer(address);
    }
    return nullptr;
}

}

#if UINTPTR_MAX == 0xFFFFFFFFu
Machine::Machine() : overlays_{generated::kProgramImages, os::SetExecutable} {}
#else
Machine::Machine() : overlays_{generated::kProgramImages, nullptr} {}
#endif

std::unique_ptr<Machine> Machine::Boot(DiscSource& disc, ExitFn on_exit) {
    if (!LoadExecutable(disc)) {
        return nullptr;
    }
    disc.BindSlotLbas({g_EmiSlotLbas, kEmiSlotCount});
    std::unique_ptr<Machine> machine{new Machine()};
    ResolveDiscImages(machine->overlays_, disc);
    if (!InstallProgramLoader(machine->overlays_) || !AttachDisc(disc)) {
        return nullptr;
    }
#if UINTPTR_MAX == 0xFFFFFFFFu
    if (!InstallCallRedirect(machine->overlays_, on_exit)) {
        Log::Error("game",
                   "cannot install the call redirect on this platform; the game cannot run here");
        return nullptr;
    }
#else
    (void)on_exit;
#endif
    if (!StartGame(RunGame)) {
        Log::Error("game", "cannot create the game's stack; free some memory and start again");
        return nullptr;
    }
    Psyz_SetVSyncCb(OnVSync);
    return machine;
}

Frame Machine::RunFrame(const Pads& pads) {
    if (!running_) {
        return {.number = frame_, .running = false};
    }
    SetPads(pads);
    running_ = ResumeGame();
    if (running_) {
        ++frame_;
    }
    return {.number = frame_, .running = running_};
}

bool Machine::Read(std::uint32_t address, std::span<std::uint8_t> out) {
    const std::uint8_t* from = HostAddress(address, out.size());
    if (!from) {
        return false;
    }
    std::memcpy(out.data(), from, out.size());
    return true;
}

bool Machine::Write(std::uint32_t address, std::span<const std::uint8_t> in) {
    std::uint8_t* to = HostAddress(address, in.size());
    if (!to) {
        return false;
    }
    std::memcpy(to, in.data(), in.size());
    return true;
}

std::span<const ProgramImage> Machine::Functions() {
    return generated::kProgramImages;
}

}
