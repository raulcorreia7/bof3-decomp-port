#include "machine.h"

#include "psx/address_space.h"
#include "psx/audio.h"
#include "psx/backend.h"
#include "psx/call_hooks.h"
#include "psx/cd.h"
#include "psx/disc_source.h"
#include "psx/kernel.h"
#include "psx/movie.h"
#include "psx/psx_exe.h"
#include "psx/snapshot.h"
#include "psx/vsync.h"

#include "core/endian.h"
#include "core/log.h"
#include "core/platform.h"
#include "engine/game.h"
#include "engine/images.h"
#include "engine/overlay_registry.h"
#include "observe.h"
#if CORE_PTR32
#include "psx/memory.h"

#include "engine/call_redirect.h"
#endif

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace engine
{
namespace
{
constexpr std::size_t kPort1HighButtonsByte = 3;
constexpr std::uint32_t kSnapshotMetaVersion = 1U;
constexpr std::size_t kSnapshotMetaBytes = 16U;
constexpr std::size_t kSnapshotSlotMetaHeaderBytes = 32U;
constexpr std::size_t kMetaPointerWidthOffset = 4U;
constexpr std::size_t kMetaImageCountOffset = 8U;
constexpr std::size_t kMetaFrameOffset = 12U;
constexpr std::size_t kMetaTimestampOffset = 16U;
constexpr std::size_t kMetaThumbWidthOffset = 24U;
constexpr std::size_t kMetaThumbHeightOffset = 28U;
constexpr std::uint32_t kMaxThumbWidth = 640U;
constexpr std::uint32_t kMaxThumbHeight = 480U;
constexpr std::size_t kRgbBytesPerPixel = 3U;
constexpr int kMainLoopYieldMode = 2;

const Game* s_game = nullptr;
OverlayRegistry* s_overlays = nullptr;
std::uint64_t s_frame_boundaries = 0;

class ScopedExecGuard
{
public:
    ScopedExecGuard(OverlayRegistry& registry, std::uint32_t image_index) : m_registry(registry)
    {
        m_registry.SetActiveExecImage(image_index);
    }

    ~ScopedExecGuard() { m_registry.SetActiveExecImage(std::nullopt); }

    ScopedExecGuard(const ScopedExecGuard&) = delete;
    ScopedExecGuard& operator=(const ScopedExecGuard&) = delete;

private:
    OverlayRegistry& m_registry;
};

std::int32_t RunProgram(const psx::ExecHeader& header)
{
    if (s_overlays == nullptr || s_game == nullptr || s_game->logo_movie_path.empty() ||
        psx::AttachedDisc() == nullptr)
    {
        std::fprintf(stderr, "engine: Exec of 0x%08X: no native replacement for that program\n",
                     header.pc0);
        return 0;
    }
    const ProgramImage* image = s_overlays->FindProgram(header.key[0], header.pc0);
    if (image == nullptr)
    {
        std::fprintf(stderr, "engine: Exec of 0x%08X: no native replacement for that program\n",
                     header.pc0);
        return 0;
    }
    return Machine::PlayLogoMovie() ? 1 : 0;
}

std::vector<std::uint8_t> EncodeSnapshotMeta(std::uint32_t image_count, std::uint32_t frame,
                                             const SnapshotSlotMeta* extra)
{
    const bool has_extra = extra != nullptr;
    const std::size_t total =
        has_extra ? (kSnapshotSlotMetaHeaderBytes + extra->thumb_rgb.size()) : kSnapshotMetaBytes;
    std::vector<std::uint8_t> bytes(total, 0U);
    core::WriteInt<std::uint32_t, false>(bytes.data(), kSnapshotMetaVersion);
    core::WriteInt<std::uint32_t, false>(bytes.data() + kMetaPointerWidthOffset,
                                         static_cast<std::uint32_t>(sizeof(void*)));
    core::WriteInt<std::uint32_t, false>(bytes.data() + kMetaImageCountOffset, image_count);
    core::WriteInt<std::uint32_t, false>(bytes.data() + kMetaFrameOffset, frame);
    if (has_extra)
    {
        core::WriteInt<std::uint64_t, false>(bytes.data() + kMetaTimestampOffset,
                                             static_cast<std::uint64_t>(extra->timestamp_sec));
        core::WriteInt<std::uint32_t, false>(bytes.data() + kMetaThumbWidthOffset, extra->thumb_w);
        core::WriteInt<std::uint32_t, false>(bytes.data() + kMetaThumbHeightOffset, extra->thumb_h);
        if (!extra->thumb_rgb.empty())
        {
            std::memcpy(bytes.data() + kSnapshotSlotMetaHeaderBytes, extra->thumb_rgb.data(),
                        extra->thumb_rgb.size());
        }
    }
    return bytes;
}

bool ValidateExtendedMeta(std::span<const std::uint8_t> data)
{
    if (data.size() == kSnapshotMetaBytes)
    {
        return true;
    }
    if (data.size() < kSnapshotSlotMetaHeaderBytes)
    {
        return false;
    }
    const std::uint32_t tw = core::ReadLe32(data.data() + kMetaThumbWidthOffset);
    const std::uint32_t th = core::ReadLe32(data.data() + kMetaThumbHeightOffset);
    if (tw > kMaxThumbWidth || th > kMaxThumbHeight)
    {
        return false;
    }
    const std::size_t expected =
        kSnapshotSlotMetaHeaderBytes + (static_cast<std::size_t>(tw) * th * kRgbBytesPerPixel);
    return data.size() == expected;
}

bool ValidateSnapshotMeta(std::span<const std::uint8_t> data, std::uint32_t expected_images,
                          std::uint32_t& out_frame)
{
    if (data.size() < kSnapshotMetaBytes || !ValidateExtendedMeta(data))
    {
        return false;
    }
    const std::uint32_t abi = core::ReadLe32(data.data());
    const std::uint32_t ptr_width = core::ReadLe32(data.data() + kMetaPointerWidthOffset);
    const std::uint32_t image_count = core::ReadLe32(data.data() + kMetaImageCountOffset);
    if (abi != kSnapshotMetaVersion || ptr_width != static_cast<std::uint32_t>(sizeof(void*)) ||
        image_count != expected_images)
    {
        return false;
    }
    out_frame = core::ReadLe32(data.data() + kMetaFrameOffset);
    return true;
}

struct SnapshotScratch
{
    std::vector<std::uint8_t> ram;
    std::vector<std::uint8_t> vram;
    std::vector<std::uint8_t> gpu;
    std::vector<std::uint8_t> spu;
    std::vector<std::uint8_t> cd;
    std::vector<std::uint8_t> vsync;
    psx::SnapshotWriter writer;
};

SnapshotScratch s_snap_scratch;

void CaptureCleanRamInto(const OverlayRegistry& overlays, std::vector<std::uint8_t>& ram)
{
    ram.resize(psx::kRamSize);
    std::memcpy(ram.data(), psx::HostPointer(psx::kRamBase), psx::kRamSize);
    for (const ProgramImage* image : overlays.Installed())
    {
        for (const ImageFunction& fn : image->functions)
        {
            if (psx::InRam(fn.address) && fn.size <= psx::kRamBase + psx::kRamSize - fn.address)
            {
                psx::CopyRetailCode(fn.address, fn.size, ram.data() + (fn.address - psx::kRamBase));
            }
        }
    }
}

template <typename Sink> psx::SnapshotError AppendHardwareChunksTo(Sink& sink)
{
    if (psx::CaptureVramAndGpuSnapshot(s_snap_scratch.vram, s_snap_scratch.gpu))
    {
        if (const psx::SnapshotError err = sink.AddChunk(psx::kChunkVram, s_snap_scratch.vram);
            err != psx::SnapshotError::Ok)
        {
            return err;
        }
        if (const psx::SnapshotError err = sink.AddChunk(psx::kChunkGpu, s_snap_scratch.gpu);
            err != psx::SnapshotError::Ok)
        {
            return err;
        }
    }
    if (psx::CaptureSpuSnapshot(s_snap_scratch.spu))
    {
        if (const psx::SnapshotError err = sink.AddChunk(psx::kChunkSpu, s_snap_scratch.spu);
            err != psx::SnapshotError::Ok)
        {
            return err;
        }
    }
    if (psx::CaptureCdSnapshot(s_snap_scratch.cd))
    {
        if (const psx::SnapshotError err = sink.AddChunk(psx::kChunkCd, s_snap_scratch.cd);
            err != psx::SnapshotError::Ok)
        {
            return err;
        }
    }
    if (!psx::CaptureVSyncSnapshot(s_snap_scratch.vsync))
    {
        return psx::SnapshotError::InvalidPayload;
    }
    return sink.AddChunk(psx::kChunkKernel, s_snap_scratch.vsync);
}

void RestoreHardwareChunks(const psx::SnapshotArchive& archive)
{
    const psx::SnapshotChunk* vram = archive.FindChunk(psx::kChunkVram);
    const psx::SnapshotChunk* gpu = archive.FindChunk(psx::kChunkGpu);
    if (vram != nullptr && gpu != nullptr)
    {
        (void)psx::RestoreVramAndGpuSnapshot(vram->data, gpu->data);
    }
    if (const psx::SnapshotChunk* spu = archive.FindChunk(psx::kChunkSpu); spu != nullptr)
    {
        (void)psx::RestoreSpuSnapshot(spu->data);
        psx::ArmAudioSmoothRamp();
    }
    if (const psx::SnapshotChunk* cd = archive.FindChunk(psx::kChunkCd); cd != nullptr)
    {
        (void)psx::RestoreCdSnapshot(cd->data);
    }
    if (const psx::SnapshotChunk* krnl = archive.FindChunk(psx::kChunkKernel); krnl != nullptr)
    {
        (void)psx::RestoreVSyncSnapshot(krnl->data);
    }
}

bool MapAddressSpace()
{
#if CORE_PTR32
    constexpr std::uint32_t kPage = 0x1000U;
    return psx::MapFixed(psx::kRamBase, psx::kRamSize, "main RAM") &&
           psx::MapFixed(psx::kScratchpadBase & ~(kPage - 1), kPage, "the scratchpad");
#else
    return true;
#endif
}

bool LoadExecutable(psx::DiscSource& disc, std::string_view boot_exe)
{
    const auto file = disc.ReadFile(boot_exe);
    psx::PsxExe exe{};
    if (!file || !MapAddressSpace() || !psx::LoadPsxExe(*file, exe))
    {
        return false;
    }
    core::Log::Debug("game", "loaded \"{}\" ({} bytes) at 0x{:08X}, entry 0x{:08X}", boot_exe,
                     exe.t_size, exe.t_addr, exe.pc0);
    return true;
}

void SetPads(const Pads& pads)
{
    constexpr char kDigitalPad = 0x41;
    constexpr int kButtonShift = 8;
    constexpr unsigned kByteMask = 0xFFU;
    std::array<char, psx::kPadBufferSize> port1{};
    port1[1] = kDigitalPad;
    const unsigned mask = pads.port1;
    port1[2] = static_cast<char>((~mask) & kByteMask);
    port1[kPort1HighButtonsByte] = static_cast<char>((~(mask >> kButtonShift)) & kByteMask);
    psx::SetPadBuffer(0, port1);
    std::array<char, psx::kPadBufferSize> disconnected{};
    disconnected.fill(static_cast<char>(kByteMask));
    psx::SetPadBuffer(1, disconnected);
}

void RunGame()
{
    psx::SeedKernelRam();
    s_game->main();
}

std::uint8_t* HostAddress(std::uint32_t address, std::size_t size)
{
    if (address - psx::kRamBase < psx::kRamSize && size <= psx::kRamBase + psx::kRamSize - address)
    {
        return psx::HostPointer(address);
    }
    if (address - psx::kScratchpadBase < psx::kScratchpadSize &&
        size <= psx::kScratchpadBase + psx::kScratchpadSize - address)
    {
        return psx::HostPointer(address);
    }
    return nullptr;
}

}

#if CORE_PTR32
Machine::Machine(std::span<const ProgramImage> overlays) : m_overlays{overlays, psx::SetExecutable}
{
    s_overlays = &m_overlays;
}
#else
Machine::Machine(std::span<const ProgramImage> overlays) : m_overlays{overlays, nullptr}
{
    s_overlays = &m_overlays;
}
#endif

Machine::~Machine()
{
    if (s_overlays == &m_overlays)
    {
        s_overlays = nullptr;
    }
}

std::unique_ptr<Machine> Machine::Boot(psx::DiscSource& disc, const Game& game, ExitFn on_exit)
{
    if (game.main == nullptr)
    {
        core::Log::Error("game", "game descriptor has no entry point");
        return nullptr;
    }
    s_game = &game;
    if (!LoadExecutable(disc, game.boot_exe))
    {
        return nullptr;
    }
    std::unique_ptr<Machine> machine{new Machine(game.overlays)};
    machine->m_overlays.SetOnChange(&ObserveImagesChanged);
    if (game.on_boot != nullptr && !game.on_boot(disc, machine->m_overlays))
    {
        return nullptr;
    }
    psx::SetProgramRunner(&RunProgram);
    if (!psx::AttachDisc(disc))
    {
        return nullptr;
    }
#if CORE_PTR32
    if (!InstallCallRedirect(machine->m_overlays, on_exit))
    {
        core::Log::Error(
            "game", "cannot install the call redirect on this platform; the game cannot run here");
        return nullptr;
    }
#else
    (void)on_exit;
#endif
    if (!psx::StartGame(RunGame))
    {
        core::Log::Error("game",
                         "cannot create the game's stack; free some memory and start again");
        return nullptr;
    }
    psx::ResetVSyncState();
    s_frame_boundaries = 0;
    return machine;
}

VBlankStep Machine::StepVBlank(const Pads& pads, bool present_display, unsigned ff_substeps)
{
    if (!m_running || psx::QuitRequested())
    {
        m_running = false;
        return {.vsync = m_vsync, .frame = m_frame, .presented = false, .running = false};
    }
    SetPads(pads);
    psx::RefreshPadBuffers();

    bool presented = false;
    if (psx::PendingVBlanks() == 0)
    {
        m_running = psx::ResumeGame();
        if (!m_running)
        {
            return {.vsync = m_vsync, .frame = m_frame, .presented = false, .running = false};
        }
        presented = true;
        ++m_frame;
    }

    psx::DeliverCdSectors();
    psx::RunKernelVBlank();
    psx::PumpAudioVBlank(ff_substeps);
    psx::ConsumeOneVBlank();
    if (present_display)
    {
        psx::PresentVBlank();
        if (psx::QuitRequested())
        {
            m_running = false;
        }
    }
    m_vsync = psx::VSyncCount();
    return {.vsync = m_vsync, .frame = m_frame, .presented = presented, .running = m_running};
}

bool Machine::SoftReset(psx::DiscSource& disc)
{
    if (s_game == nullptr)
    {
        return false;
    }
    psx::ShutdownKernel();
    m_overlays.ForgetAll();
    m_overlays.SetActiveExecImage(std::nullopt);
    m_overlays.SetPendingTransferImage(std::nullopt);
    std::memset(psx::HostPointer(psx::kRamBase), 0, psx::kRamSize);
    std::memset(psx::HostPointer(psx::kScratchpadBase), 0, psx::kScratchpadSize);
    psx::ResetGpuForSoftReset();
    psx::FlushSpuCdRing();
    psx::ArmAudioSmoothRamp();
    if (!LoadExecutable(disc, s_game->boot_exe) ||
        (s_game->on_boot != nullptr && !s_game->on_boot(disc, m_overlays)) ||
        !psx::AttachDisc(disc) || !psx::StartGame(RunGame))
    {
        return false;
    }
    psx::SetProgramRunner(&RunProgram);
    psx::ResetVSyncState();
    s_frame_boundaries = 0;
    m_vsync = 0;
    m_frame = 0;
    m_running = true;
    ObserveImagesChanged(m_overlays);
    return true;
}

bool Machine::CanSnapshot() const
{
    return m_overlays.CanSnapshot() && psx::ActiveThreadIndex() == 0 &&
           psx::LastYieldMode() == kMainLoopYieldMode;
}

template <typename Sink>
psx::SnapshotError PopulateSnapshotSink(Sink& sink, const OverlayRegistry& overlays, long frame,
                                        const SnapshotSlotMeta* extra_meta)
{
    const auto meta = EncodeSnapshotMeta(static_cast<std::uint32_t>(overlays.All().size()),
                                         static_cast<std::uint32_t>(frame), extra_meta);
    if (const psx::SnapshotError err = sink.AddChunk(psx::kChunkMeta, meta);
        err != psx::SnapshotError::Ok)
    {
        return err;
    }
    if (const psx::SnapshotError err =
            sink.AddChunk(psx::kChunkImages, overlays.SerializeImagesChunk());
        err != psx::SnapshotError::Ok)
    {
        return err;
    }
    CaptureCleanRamInto(overlays, s_snap_scratch.ram);
    if (const psx::SnapshotError err = sink.AddChunk(psx::kChunkRam, s_snap_scratch.ram);
        err != psx::SnapshotError::Ok)
    {
        return err;
    }
    const std::span<const std::uint8_t> scratch(psx::HostPointer(psx::kScratchpadBase),
                                                psx::kScratchpadSize);
    if (const psx::SnapshotError err = sink.AddChunk(psx::kChunkScratch, scratch);
        err != psx::SnapshotError::Ok)
    {
        return err;
    }
    return AppendHardwareChunksTo(sink);
}

psx::SnapshotError Machine::CaptureSnapshot(psx::SnapshotArchive& out,
                                            const SnapshotSlotMeta* extra_meta) const
{
    if (!CanSnapshot())
    {
        return psx::SnapshotError::UnsafeState;
    }
    psx::SnapshotArchive archive(m_vsync);
    if (const psx::SnapshotError err =
            PopulateSnapshotSink(archive, m_overlays, m_frame, extra_meta);
        err != psx::SnapshotError::Ok)
    {
        return err;
    }
    out = std::move(archive);
    return psx::SnapshotError::Ok;
}

psx::SnapshotError Machine::CaptureSnapshotBytes(std::vector<std::uint8_t>& out_bytes) const
{
    if (!CanSnapshot())
    {
        return psx::SnapshotError::UnsafeState;
    }
    s_snap_scratch.writer.Reset(m_vsync);
    if (const psx::SnapshotError err =
            PopulateSnapshotSink(s_snap_scratch.writer, m_overlays, m_frame, nullptr);
        err != psx::SnapshotError::Ok)
    {
        return err;
    }
    s_snap_scratch.writer.FinishInto(out_bytes);
    return psx::SnapshotError::Ok;
}

psx::SnapshotError Machine::RestoreSnapshot(const psx::SnapshotArchive& archive)
{
    if (!CanSnapshot())
    {
        return psx::SnapshotError::UnsafeState;
    }
    const psx::SnapshotChunk* meta = archive.FindChunk(psx::kChunkMeta);
    const psx::SnapshotChunk* images = archive.FindChunk(psx::kChunkImages);
    const psx::SnapshotChunk* ram = archive.FindChunk(psx::kChunkRam);
    const psx::SnapshotChunk* scratch = archive.FindChunk(psx::kChunkScratch);
    std::uint32_t restored_frame = 0;
    std::vector<OverlayRegistry::InstalledImageRecord> records;
    if (meta == nullptr || images == nullptr || ram == nullptr || scratch == nullptr ||
        ram->data.size() != psx::kRamSize || scratch->data.size() != psx::kScratchpadSize ||
        !ValidateSnapshotMeta(meta->data, static_cast<std::uint32_t>(m_overlays.All().size()),
                              restored_frame) ||
        !m_overlays.ValidateImagesChunk(images->data, records))
    {
        return psx::SnapshotError::InvalidPayload;
    }

    m_overlays.ForgetAll();
    std::memcpy(psx::HostPointer(psx::kRamBase), ram->data.data(), psx::kRamSize);
    std::memcpy(psx::HostPointer(psx::kScratchpadBase), scratch->data.data(), psx::kScratchpadSize);
    m_overlays.RestoreInstalledImages(records, true);
    RestoreHardwareChunks(archive);
    m_vsync = archive.Header().vsync_count;
    m_frame = static_cast<long>(restored_frame);
    ObserveImagesChanged(m_overlays);
    return psx::SnapshotError::Ok;
}

bool Machine::PreviewSnapshotVisuals(const psx::SnapshotArchive& archive)
{
    const psx::SnapshotChunk* vram = archive.FindChunk(psx::kChunkVram);
    const psx::SnapshotChunk* gpu = archive.FindChunk(psx::kChunkGpu);
    if (vram == nullptr || gpu == nullptr)
    {
        return false;
    }
    return psx::RestoreVramAndGpuSnapshot(vram->data, gpu->data);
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

bool Machine::PlayLogoMovie()
{
    if (s_overlays == nullptr || s_game == nullptr || s_game->logo_movie_path.empty() ||
        psx::AttachedDisc() == nullptr)
    {
        return false;
    }
    const ScopedExecGuard exec_guard(*s_overlays, OverlayRegistry::kNoExecImage);
    const psx::LogoMovieSpec spec{
        .path = s_game->logo_movie_path,
        .sectors = s_game->logo_movie_sectors,
        .is_pal = s_game->is_pal,
    };
    return psx::PlayLogoMovie(*psx::AttachedDisc(), spec);
}

void Machine::OnFrameBoundary()
{
    ++s_frame_boundaries;
}

std::uint64_t Machine::FrameBoundaryCount()
{
    return s_frame_boundaries;
}

} // namespace engine

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    int Port_PlayLogoMovie(void)
    {
        return engine::Machine::PlayLogoMovie() ? 1 : 0;
    }

    void Port_OnFrameBoundary(void)
    {
        engine::Machine::OnFrameBoundary();
    }
}
// NOLINTEND(readability-identifier-naming)
