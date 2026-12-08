#include "machine.h"

#include "app/overlay_registry.h"
#include "base/endian.h"
#include "base/log.h"
#include "base/platform.h"
#include "game/images.h"
#include "game/interface.h"
#include "psx/address_space.h"
#include "psx/audio.h"
#include "psx/backend.h"
#include "psx/call_hooks.h"
#include "psx/cd.h"
#include "psx/disc_source.h"
#include "psx/kernel.h"
#include "psx/psx_exe.h"
#include "psx/snapshot.h"
#include "psx/vsync.h"

#include "observe.h"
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
#include <utility>
#include <vector>

namespace bof3
{
namespace
{
constexpr std::size_t kPort1HighButtonsByte = 3;
constexpr std::size_t kSnapshotMetaBytes = 16U;
constexpr std::size_t kMetaPointerWidthOffset = 4U;
constexpr std::size_t kMetaImageCountOffset = 8U;
constexpr std::size_t kMetaFrameOffset = 12U;
const GameInterface* s_game = nullptr;

std::array<std::uint8_t, kSnapshotMetaBytes> EncodeSnapshotMeta(std::uint32_t image_count,
                                                                std::uint32_t frame)
{
    std::array<std::uint8_t, kSnapshotMetaBytes> bytes{};
    WriteInt<std::uint32_t, false>(bytes.data(), BOF3_GAME_API_VERSION);
    WriteInt<std::uint32_t, false>(bytes.data() + kMetaPointerWidthOffset,
                                   static_cast<std::uint32_t>(sizeof(void*)));
    WriteInt<std::uint32_t, false>(bytes.data() + kMetaImageCountOffset, image_count);
    WriteInt<std::uint32_t, false>(bytes.data() + kMetaFrameOffset, frame);
    return bytes;
}

bool ValidateSnapshotMeta(std::span<const std::uint8_t> data, std::uint32_t expected_images,
                          std::uint32_t& out_frame)
{
    if (data.size() != kSnapshotMetaBytes)
    {
        return false;
    }
    const std::uint32_t abi = ReadLe32(data.data());
    const std::uint32_t ptr_width = ReadLe32(data.data() + kMetaPointerWidthOffset);
    const std::uint32_t image_count = ReadLe32(data.data() + kMetaImageCountOffset);
    if (abi != BOF3_GAME_API_VERSION || ptr_width != static_cast<std::uint32_t>(sizeof(void*)) ||
        image_count != expected_images)
    {
        return false;
    }
    out_frame = ReadLe32(data.data() + kMetaFrameOffset);
    return true;
}

std::vector<std::uint8_t> CaptureCleanRam(const OverlayRegistry& overlays)
{
    std::vector<std::uint8_t> ram(kRamSize);
    std::memcpy(ram.data(), HostPointer(kRamBase), kRamSize);
    for (const ProgramImage* image : overlays.Installed())
    {
        for (const ImageFunction& fn : image->functions)
        {
            if (InRam(fn.address) && fn.size <= kRamBase + kRamSize - fn.address)
            {
                CopyRetailCode(fn.address, fn.size, ram.data() + (fn.address - kRamBase));
            }
        }
    }
    return ram;
}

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
    ResetVSyncState();
    return machine;
}

VBlankStep Machine::StepVBlank(const Pads& pads)
{
    if (!m_running)
    {
        return {.vsync = m_vsync, .frame = m_frame, .presented = false, .running = false};
    }
    SetPads(pads);
    RefreshPadBuffers();

    bool presented = false;
    if (PendingVBlanks() == 0)
    {
        m_running = ResumeGame();
        if (!m_running)
        {
            return {.vsync = m_vsync, .frame = m_frame, .presented = false, .running = false};
        }
        presented = true;
        ++m_frame;
    }

    PresentVBlank();
    DeliverCdSectors();
    RunKernelVBlank();
    PumpAudioVBlank();
    ConsumeOneVBlank();
    m_vsync = VSyncCount();
    return {.vsync = m_vsync, .frame = m_frame, .presented = presented, .running = true};
}

bool Machine::CanSnapshot() const
{
    return m_overlays.CanSnapshot() && ActiveThreadIndex() == 0;
}

SnapshotError Machine::CaptureSnapshot(SnapshotArchive& out) const
{
    if (!CanSnapshot())
    {
        return SnapshotError::UnsafeState;
    }
    SnapshotArchive archive(m_vsync);
    const auto meta = EncodeSnapshotMeta(static_cast<std::uint32_t>(m_overlays.All().size()),
                                         static_cast<std::uint32_t>(m_frame));
    if (const SnapshotError err = archive.AddChunk(kChunkMeta, meta); err != SnapshotError::Ok)
    {
        return err;
    }
    const std::vector<std::uint8_t> images = m_overlays.SerializeImagesChunk();
    if (const SnapshotError err = archive.AddChunk(kChunkImages, images); err != SnapshotError::Ok)
    {
        return err;
    }
    const std::vector<std::uint8_t> ram = CaptureCleanRam(m_overlays);
    if (const SnapshotError err = archive.AddChunk(kChunkRam, ram); err != SnapshotError::Ok)
    {
        return err;
    }
    const std::span<const std::uint8_t> scratch(HostPointer(kScratchpadBase), kScratchpadSize);
    if (const SnapshotError err = archive.AddChunk(kChunkScratch, scratch);
        err != SnapshotError::Ok)
    {
        return err;
    }
    out = std::move(archive);
    return SnapshotError::Ok;
}

SnapshotError Machine::RestoreSnapshot(const SnapshotArchive& archive)
{
    if (!CanSnapshot())
    {
        return SnapshotError::UnsafeState;
    }
    const SnapshotChunk* meta = archive.FindChunk(kChunkMeta);
    const SnapshotChunk* images = archive.FindChunk(kChunkImages);
    const SnapshotChunk* ram = archive.FindChunk(kChunkRam);
    const SnapshotChunk* scratch = archive.FindChunk(kChunkScratch);
    std::uint32_t restored_frame = 0;
    std::vector<OverlayRegistry::InstalledImageRecord> records;
    if (meta == nullptr || images == nullptr || ram == nullptr || scratch == nullptr ||
        ram->data.size() != kRamSize || scratch->data.size() != kScratchpadSize ||
        !ValidateSnapshotMeta(meta->data, static_cast<std::uint32_t>(m_overlays.All().size()),
                              restored_frame) ||
        !m_overlays.ValidateImagesChunk(images->data, records))
    {
        return SnapshotError::InvalidPayload;
    }

    m_overlays.ForgetAll();
    std::memcpy(HostPointer(kRamBase), ram->data.data(), kRamSize);
    std::memcpy(HostPointer(kScratchpadBase), scratch->data.data(), kScratchpadSize);
    m_overlays.RestoreInstalledImages(records, true);
    RebindEmiHandlers();
    m_vsync = archive.Header().vsync_count;
    m_frame = static_cast<long>(restored_frame);
    ObserveImagesChanged(m_overlays);
    return SnapshotError::Ok;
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
