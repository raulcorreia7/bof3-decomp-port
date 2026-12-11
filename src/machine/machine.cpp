#include "machine/machine.h"

#include "psx/address_space.h"
#include "psx/arena.h"
#include "psx/audio.h"
#include "psx/cd.h"
#include "psx/console.h"
#include "psx/disc.h"
#include "psx/kernel.h"
#include "psx/memcard.h"
#include "psx/movie.h"
#include "psx/psyq_ext.h"
#include "psx/snapshot.h"
#include "psx/spu.h"
#include "psx/video.h"
#include "psx/vsync.h"

#include "core/arena.h"
#include "core/hash.h"
#include "core/log.h"
#include "core/memory.h"
#include "machine/game.h"
#include "machine/images.h"
#include "machine/overlay_registry.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace machine
{
namespace
{
constexpr std::size_t kPort1HighButtonsByte = 3;
constexpr int kMainLoopYieldMode = 2;

Machine* s_active_machine = nullptr;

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
    if (s_active_machine == nullptr || psx::AttachedDisc() == nullptr)
    {
        std::fprintf(stderr, "engine: Exec of 0x%08X: no native replacement for that program\n",
                     header.pc0);
        return 0;
    }
    if (!Machine::PlayLogoMovie())
    {
        std::fprintf(stderr, "engine: Exec of 0x%08X: no native replacement for that program\n",
                     header.pc0);
        return 0;
    }
    return 1;
}

bool ValidateSnapshotMeta(std::span<const std::uint8_t> data, std::uint32_t expected_images,
                          std::uint32_t& out_frame)
{
    psx::SnapshotMeta meta{};
    if (!psx::DecodeSnapshotMeta(data, meta) || meta.abi_version != psx::kSnapshotMetaVersion ||
        meta.pointer_width != static_cast<std::uint32_t>(sizeof(void*)) ||
        meta.image_count != expected_images)
    {
        return false;
    }
    out_frame = meta.frame;
    return true;
}

constexpr std::size_t kMaxSnapshotWriteBytes = std::size_t{6U} * 1024U * 1024U;

struct ResidentStateGuard
{
    std::uint64_t build_id = 0U;
    std::uint64_t reloc_version = 0U;
};

constexpr std::size_t kResidentGuardBytes = sizeof(ResidentStateGuard);
constexpr std::uint64_t kResidentRelocVersion = 2U;
constexpr std::uint64_t kRelocPtrMagic = 0xB0F30000ULL;
constexpr unsigned kRelocPtrShift = 32U;
constexpr std::uint64_t kRelocGuestMask = 0xFFFFFFFFULL;
constexpr std::uint64_t kGpuTagTermMask = 0x00FFFFFFFFFFFFFFULL;
constexpr unsigned kGuestAddrShift = 32U;

std::size_t ResidentStateTotalBytes(std::span<const StateRegion> regions) noexcept
{
    std::size_t total = 0U;
    for (const StateRegion& region : regions)
    {
        total += region.ResolvedSize();
    }
    return total;
}

ResidentStateGuard ComputeResidentGuard(std::span<const StateRegion> regions,
                                        std::span<const StatePointerSpan> pointers) noexcept
{
    std::uint64_t layout_hash = core::kFnv1a64OffsetBasis;
    const auto ptr_width = static_cast<std::uint64_t>(sizeof(void*));
    layout_hash = core::Fnv1a64Update(
        layout_hash, {reinterpret_cast<const std::uint8_t*>(&ptr_width), sizeof(ptr_width)});
    const auto count = static_cast<std::uint64_t>(regions.size());
    layout_hash = core::Fnv1a64Update(
        layout_hash, {reinterpret_cast<const std::uint8_t*>(&count), sizeof(count)});
    for (const StateRegion& region : regions)
    {
        const auto sz = static_cast<std::uint64_t>(region.ResolvedSize());
        layout_hash = core::Fnv1a64Update(layout_hash,
                                          {reinterpret_cast<const std::uint8_t*>(&sz), sizeof(sz)});
    }
    const auto span_count = static_cast<std::uint64_t>(pointers.size());
    layout_hash = core::Fnv1a64Update(
        layout_hash, {reinterpret_cast<const std::uint8_t*>(&span_count), sizeof(span_count)});
    for (const StatePointerSpan& span : pointers)
    {
        const std::array<std::uint32_t, 4> fields = {span.region_index, span.base_offset,
                                                     span.stride, span.count};
        layout_hash = core::Fnv1a64Update(
            layout_hash, {reinterpret_cast<const std::uint8_t*>(fields.data()), sizeof(fields)});
    }
    return ResidentStateGuard{.build_id = layout_hash, .reloc_version = kResidentRelocVersion};
}

void ZeroBindingInRegions(std::span<const StateRegion> regions,
                          std::span<const std::size_t> region_offsets,
                          const OverlayDataBinding& binding, std::vector<std::uint8_t>& out)
{
    const std::size_t bsize = binding.ResolvedSize();
    if (binding.dest == nullptr || bsize == 0U)
    {
        return;
    }
    const auto dest_addr = reinterpret_cast<std::uintptr_t>(binding.dest);
    for (std::size_t i = 0; i < regions.size(); ++i)
    {
        const StateRegion& region = regions[i];
        const void* const rptr = region.ResolvedPtr();
        const std::size_t rsize = region.ResolvedSize();
        if (rptr == nullptr || rsize == 0U)
        {
            continue;
        }
        const auto base = reinterpret_cast<std::uintptr_t>(rptr);
        if (dest_addr >= base && dest_addr - base <= rsize && bsize <= rsize - (dest_addr - base))
        {
            const auto rel = static_cast<std::size_t>(dest_addr - base);
            core::MemorySet(out.data() + region_offsets[i] + rel, 0, bsize);
            return;
        }
    }
}

void ZeroInstalledDataBindings(std::span<const StateRegion> regions,
                               std::span<const std::size_t> region_offsets,
                               const OverlayRegistry& overlays, std::vector<std::uint8_t>& out)
{
    for (const ProgramImage* image : overlays.Installed())
    {
        if (image == nullptr)
        {
            continue;
        }
        for (const OverlayDataBinding& binding : image->data_bindings)
        {
            ZeroBindingInRegions(regions, region_offsets, binding, out);
        }
    }
}

bool IsPassThroughResidentSlotValue(std::uintptr_t raw) noexcept
{
    if (raw == 0U || raw == std::numeric_limits<std::uintptr_t>::max())
    {
        return true;
    }
    if constexpr (sizeof(std::uintptr_t) == sizeof(std::uint64_t))
    {
        if ((raw & kGpuTagTermMask) == kGpuTagTermMask)
        {
            return true;
        }
        return (raw >> kGuestAddrShift) == 0U &&
               psx::HostPointer(static_cast<std::uint32_t>(raw)) != nullptr;
    }
    return false;
}

bool PackResidentPointerSlot(std::uint8_t* slot) noexcept
{
    std::uintptr_t raw = 0U;
    core::MemoryCopy(&raw, slot, sizeof(raw));
    if (IsPassThroughResidentSlotValue(raw))
    {
        return true;
    }
    const std::uint32_t guest = psx::PackableGuestAddress(reinterpret_cast<const void*>(raw));
    if (guest == 0U)
    {
        return false;
    }
    if constexpr (sizeof(std::uintptr_t) == sizeof(std::uint64_t))
    {
        const std::uint64_t tagged =
            (kRelocPtrMagic << kRelocPtrShift) | static_cast<std::uint64_t>(guest);
        core::MemoryCopy(slot, &tagged, sizeof(tagged));
    }
    else
    {
        const auto narrowed = static_cast<std::uintptr_t>(guest);
        core::MemoryCopy(slot, &narrowed, sizeof(narrowed));
    }
    return true;
}

void UnpackResidentPointerSlot(std::uint8_t* slot) noexcept
{
    if constexpr (sizeof(std::uintptr_t) == sizeof(std::uint64_t))
    {
        std::uint64_t val = 0U;
        core::MemoryCopy(&val, slot, sizeof(val));
        if ((val >> kRelocPtrShift) != kRelocPtrMagic)
        {
            return;
        }
        const auto guest = static_cast<std::uint32_t>(val & kRelocGuestMask);
        std::uint8_t* const host = psx::HostPointer(guest);
        const auto ptr_val = reinterpret_cast<std::uintptr_t>(host);
        core::MemoryCopy(slot, &ptr_val, sizeof(ptr_val));
    }
    else
    {
        std::uintptr_t raw = 0U;
        core::MemoryCopy(&raw, slot, sizeof(raw));
        if (raw == 0U)
        {
            return;
        }
        if (std::uint8_t* const host = psx::HostPointer(static_cast<std::uint32_t>(raw));
            host != nullptr)
        {
            const auto ptr_val = reinterpret_cast<std::uintptr_t>(host);
            core::MemoryCopy(slot, &ptr_val, sizeof(ptr_val));
        }
    }
}

bool PackResidentPointerSpan(std::span<const StateRegion> regions,
                             std::span<const std::size_t> offsets, const StatePointerSpan& span,
                             std::vector<std::uint8_t>& out) noexcept
{
    if (span.region_index >= regions.size())
    {
        return true;
    }
    const std::size_t region_size = regions[span.region_index].ResolvedSize();
    const std::size_t region_off = offsets[span.region_index];
    for (std::uint32_t k = 0; k < span.count; ++k)
    {
        const std::size_t rel = static_cast<std::size_t>(span.base_offset) +
                                (static_cast<std::size_t>(k) * span.stride);
        if (rel + sizeof(std::uintptr_t) <= region_size)
        {
            if (!PackResidentPointerSlot(out.data() + region_off + rel))
            {
                return false;
            }
        }
    }
    return true;
}

bool CaptureResidentStateInto(std::span<const StateRegion> regions,
                              std::span<const StatePointerSpan> pointers,
                              const OverlayRegistry& overlays, std::vector<std::uint8_t>& out)
{
    const ResidentStateGuard guard = ComputeResidentGuard(regions, pointers);
    out.resize(kResidentGuardBytes + ResidentStateTotalBytes(regions));
    core::MemoryCopy(out.data(), &guard, kResidentGuardBytes);
    std::vector<std::size_t> offsets(regions.size(), 0U);
    std::size_t offset = kResidentGuardBytes;
    for (std::size_t i = 0; i < regions.size(); ++i)
    {
        offsets[i] = offset;
        const void* const rptr = regions[i].ResolvedPtr();
        const std::size_t rsize = regions[i].ResolvedSize();
        if (rptr != nullptr && rsize > 0U)
        {
            core::MemoryCopy(out.data() + offset, rptr, rsize);
        }
        offset += rsize;
    }
    ZeroInstalledDataBindings(regions, offsets, overlays, out);
    for (const StatePointerSpan& span : pointers)
    {
        if (!PackResidentPointerSpan(regions, offsets, span, out))
        {
            return false;
        }
    }
    return true;
}

bool ValidateResidentStateFrom(std::span<const StateRegion> regions,
                               std::span<const StatePointerSpan> pointers,
                               std::span<const std::uint8_t> in) noexcept
{
    if (in.size() != kResidentGuardBytes + ResidentStateTotalBytes(regions))
    {
        return false;
    }
    ResidentStateGuard stored{};
    core::MemoryCopy(&stored, in.data(), kResidentGuardBytes);
    const ResidentStateGuard expected = ComputeResidentGuard(regions, pointers);
    if (stored.build_id != expected.build_id || stored.reloc_version != expected.reloc_version)
    {
        core::Log::Warn("state",
                        "rejecting snapshot: resident build or relocation layout mismatch");
        return false;
    }
    return true;
}

void UnpackResidentPointerSpan(std::span<const StateRegion> regions,
                               const StatePointerSpan& span) noexcept
{
    if (span.region_index >= regions.size())
    {
        return;
    }
    const StateRegion& region = regions[span.region_index];
    void* const rptr = region.ResolvedPtr();
    const std::size_t rsize = region.ResolvedSize();
    if (rptr == nullptr)
    {
        return;
    }
    auto* const base = static_cast<std::uint8_t*>(rptr);
    for (std::uint32_t k = 0; k < span.count; ++k)
    {
        const std::size_t rel = static_cast<std::size_t>(span.base_offset) +
                                (static_cast<std::size_t>(k) * span.stride);
        if (rel + sizeof(std::uintptr_t) <= rsize)
        {
            UnpackResidentPointerSlot(base + rel);
        }
    }
}

bool RestoreResidentStateFrom(std::span<const StateRegion> regions,
                              std::span<const StatePointerSpan> pointers,
                              std::span<const std::uint8_t> in) noexcept
{
    if (!ValidateResidentStateFrom(regions, pointers, in))
    {
        return false;
    }
    std::size_t offset = kResidentGuardBytes;
    for (const StateRegion& region : regions)
    {
        void* const rptr = region.ResolvedPtr();
        const std::size_t rsize = region.ResolvedSize();
        if (rptr != nullptr && rsize > 0U)
        {
            core::MemoryCopy(rptr, in.data() + offset, rsize);
        }
        offset += rsize;
    }
    for (const StatePointerSpan& span : pointers)
    {
        UnpackResidentPointerSpan(regions, span);
    }
    return true;
}

psx::SnapshotError AddIfCaptured(psx::SnapshotWriter& sink, bool captured, const psx::ChunkId& id,
                                 const std::vector<std::uint8_t>& buf)
{
    return captured ? sink.AddChunk(id, buf) : psx::SnapshotError::Ok;
}

psx::SnapshotError AppendAudioCdChunksTo(psx::SnapshotWriter& sink, psx::Console& console,
                                         std::vector<std::uint8_t>& scratch)
{
    if (const auto err =
            AddIfCaptured(sink, psx::CaptureSpuSnapshot(scratch), psx::kChunkSpu, scratch);
        err != psx::SnapshotError::Ok)
    {
        return err;
    }
    if (const auto err =
            AddIfCaptured(sink, psx::CaptureSndSnapshot(scratch), psx::kChunkSnd, scratch);
        err != psx::SnapshotError::Ok)
    {
        return err;
    }
    if (const auto err =
            AddIfCaptured(sink, psx::CaptureCdSnapshot(scratch), psx::kChunkCd, scratch);
        err != psx::SnapshotError::Ok)
    {
        return err;
    }
    if (const auto err =
            AddIfCaptured(sink, console.xa.CaptureSnapshot(scratch), psx::kChunkXa, scratch);
        err != psx::SnapshotError::Ok)
    {
        return err;
    }
    return AddIfCaptured(sink, console.memcards.CaptureSnapshot(scratch), psx::kChunkMemCard,
                         scratch);
}

psx::SnapshotError AppendHardwareChunksTo(psx::SnapshotWriter& sink, psx::Console& console,
                                          psx::IVideo& video, std::vector<std::uint8_t>& scratch)
{
    std::vector<std::uint8_t> gpu_tmp;
    if (video.CaptureSnapshot(scratch, gpu_tmp))
    {
        if (const auto err = sink.AddChunk(psx::kChunkVram, scratch); err != psx::SnapshotError::Ok)
        {
            return err;
        }
        if (const auto err = sink.AddChunk(psx::kChunkGpu, gpu_tmp); err != psx::SnapshotError::Ok)
        {
            return err;
        }
    }
    if (!psx::CaptureGpuGlobalsSnapshot(scratch))
    {
        return psx::SnapshotError::InvalidPayload;
    }
    if (const auto err = sink.AddChunk(psx::kChunkGpuExt, scratch); err != psx::SnapshotError::Ok)
    {
        return err;
    }
    if (const auto err = AppendAudioCdChunksTo(sink, console, scratch);
        err != psx::SnapshotError::Ok)
    {
        return err;
    }
    if (!psx::CaptureVSyncSnapshot(scratch))
    {
        return psx::SnapshotError::InvalidPayload;
    }
    return sink.AddChunk(psx::kChunkKernel, scratch);
}

bool ValidateChunkSize(const psx::SnapshotReader& reader, const psx::ChunkId& id,
                       std::size_t expected) noexcept
{
    const auto chunk = reader.FindChunk(id);
    return chunk.has_value() && chunk->version == 1U && chunk->data.size() == expected;
}

bool ValidateHardwareChunks(const psx::SnapshotReader& reader) noexcept
{
    const auto vram = reader.FindChunk(psx::kChunkVram);
    const auto gpu = reader.FindChunk(psx::kChunkGpu);
    if (!vram || !gpu || vram->version != 1U || gpu->version != 1U)
    {
        return false;
    }
    if (!ValidateChunkSize(reader, psx::kChunkLowRam, psx::LowGuestRam().size()) ||
        !ValidateChunkSize(reader, psx::kChunkSpu, psx::Spu::SnapshotSize()) ||
        !ValidateChunkSize(reader, psx::kChunkCd, psx::CdDrive::SnapshotSize()) ||
        !ValidateChunkSize(reader, psx::kChunkXa, psx::XaDecoder::SnapshotSize()) ||
        !ValidateChunkSize(reader, psx::kChunkMemCard, psx::MemoryCards::SnapshotSize()))
    {
        return false;
    }
    if (const auto gext = reader.FindChunk(psx::kChunkGpuExt);
        !gext || gext->version != 1U || !psx::ValidateGpuGlobalsSnapshot(gext->data))
    {
        return false;
    }
    if (const auto snd = reader.FindChunk(psx::kChunkSnd);
        !snd || snd->version != 1U || !psx::ValidateSndSnapshot(snd->data))
    {
        return false;
    }
    if (const auto krnl = reader.FindChunk(psx::kChunkKernel);
        !krnl || krnl->version != 1U || !psx::ValidateVSyncSnapshot(krnl->data))
    {
        return false;
    }
    return true;
}

void RestoreHardwareChunks(const psx::SnapshotReader& reader, psx::Console& console,
                           psx::IVideo& video)
{
    if (const auto lram = reader.FindChunk(psx::kChunkLowRam); lram.has_value())
    {
        (void)psx::RestoreLowGuestRam(lram->data);
    }
    const auto vram = reader.FindChunk(psx::kChunkVram);
    const auto gpu = reader.FindChunk(psx::kChunkGpu);
    if (vram.has_value() && gpu.has_value())
    {
        (void)video.RestoreSnapshot(vram->data, gpu->data);
    }
    if (const auto gext = reader.FindChunk(psx::kChunkGpuExt); gext.has_value())
    {
        (void)psx::RestoreGpuGlobalsSnapshot(gext->data);
    }
    if (const auto spu = reader.FindChunk(psx::kChunkSpu); spu.has_value())
    {
        (void)psx::RestoreSpuSnapshot(spu->data);
    }
    if (const auto snd = reader.FindChunk(psx::kChunkSnd); snd.has_value())
    {
        (void)psx::RestoreSndSnapshot(snd->data);
    }
    if (const auto cd = reader.FindChunk(psx::kChunkCd); cd.has_value())
    {
        (void)psx::RestoreCdSnapshot(cd->data);
    }
    if (const auto xa = reader.FindChunk(psx::kChunkXa); xa.has_value())
    {
        (void)console.xa.RestoreSnapshot(xa->data);
    }
    if (const auto mcrd = reader.FindChunk(psx::kChunkMemCard); mcrd.has_value())
    {
        (void)console.memcards.RestoreSnapshot(mcrd->data);
    }
    if (const auto krnl = reader.FindChunk(psx::kChunkKernel); krnl.has_value())
    {
        (void)psx::RestoreVSyncSnapshot(krnl->data);
    }
}

void ResetMachineSubsystems(psx::Console& console, psx::IVideo& video, const Game& game)
{
    console.arenas.Reset();
    console.events.Reset();
    console.xa.Reset();
    psx::ResetGuestRam();
    video.HardReset();
    psx::ResetGpuGlobals();
    psx::ClearGpuTagHostFallback();
    psx::ResetStubs();
    psx::SetPalVideoMode(game.is_pal);
    psx::InitSpu();
    psx::ResetAudioClock();
    if (game.cheats != nullptr && game.cheats->reset != nullptr)
    {
        game.cheats->reset();
    }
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

} // namespace

Machine::Machine(const Game& game, psx::IVideo& video)
    : m_prev_console(psx::SetActiveConsole(&m_console)), m_game(game), m_video(video),
      m_prev_video(psx::SetActiveVideo(&m_video)), m_overlays{game.overlays}
{
    s_active_machine = this;
}

Machine::~Machine()
{
    psx::ShutdownKernel();
    psx::SetProgramRunner(nullptr);
    m_console.Shutdown();
    if (s_active_machine == this)
    {
        s_active_machine = nullptr;
    }
    psx::SetActiveVideo(m_prev_video);
    psx::SetActiveConsole(m_prev_console);
}

void Machine::SetOnImagesChanged(OverlayRegistry::OnChangeFn fn, void* user)
{
    m_overlays.SetOnChange(fn, user);
}

void Machine::RunGameTrampoline()
{
    if (s_active_machine != nullptr)
    {
        psx::SeedKernelRam();
        s_active_machine->m_game.main();
    }
}

std::unique_ptr<Machine> Machine::Create(psx::IDiscSource& disc, const Game& game,
                                         psx::IVideo& video)
{
    if (s_active_machine != nullptr)
    {
        core::Log::Error("game", "cannot create a second live Machine in the same process");
        return nullptr;
    }
    if (game.main == nullptr)
    {
        core::Log::Error("game", "game descriptor has no entry point");
        return nullptr;
    }
    std::unique_ptr<Machine> machine{new Machine(game, video)};
    ResetMachineSubsystems(machine->m_console, machine->m_video, game);
    if (game.on_boot != nullptr && !game.on_boot(disc, machine->m_overlays))
    {
        return nullptr;
    }
    psx::SetProgramRunner(&RunProgram);
    if (!psx::AttachDisc(disc))
    {
        return nullptr;
    }
    if (!game.boot_exe.empty())
    {
        if (const auto exe = disc.Find(game.boot_exe))
        {
            const std::uint32_t exe_sectors =
                (exe->size + static_cast<std::uint32_t>(psx::kSectorSize) - 1U) /
                static_cast<std::uint32_t>(psx::kSectorSize);
            machine->m_console.cd.SetHeadLba(exe->lba + exe_sectors);
        }
    }
    if (!psx::StartGame(RunGameTrampoline))
    {
        core::Log::Error("game",
                         "cannot create the game's stack; free some memory and start again");
        return nullptr;
    }
    psx::ResetVSyncState();
    return machine;
}

VBlankStep Machine::RunVBlank(const Pads& pads)
{
    if (!m_running)
    {
        m_audio.clear();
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
            m_audio.clear();
            return {.vsync = m_vsync, .frame = m_frame, .presented = false, .running = false};
        }
        presented = true;
        ++m_frame;
    }

    psx::DeliverCdSectors();
    psx::RunKernelVBlank();
    psx::PumpAudioVBlank(m_audio);
    psx::ConsumeOneVBlank();
    m_vsync = psx::VSyncCount();
    return {.vsync = m_vsync, .frame = m_frame, .presented = presented, .running = m_running};
}

Machine::FrameInfo Machine::Frame() const
{
    FrameInfo info = m_video.GetFrameInfo();
    info.vsync = m_vsync;
    return info;
}

bool Machine::CanSnapshot() const
{
    return m_overlays.CanSnapshot() && psx::ActiveThreadIndex() == 0 &&
           psx::LastYieldMode() == kMainLoopYieldMode;
}

psx::SnapshotError FinishArenaSnapshot(core::Arena& arena, std::size_t mark,
                                       std::span<std::uint8_t> storage, psx::SnapshotWriter& sink,
                                       std::vector<std::uint8_t>& scratch,
                                       std::span<const std::uint8_t>& out_view)
{
    if (!storage.empty())
    {
        out_view = sink.FinishInPlace();
        const auto* const end_ptr = out_view.data() + out_view.size();
        const auto used = static_cast<std::size_t>(end_ptr - storage.data());
        arena.Rewind(mark + used);
        return psx::SnapshotError::Ok;
    }
    sink.FinishInto(scratch);
    const std::span<std::uint8_t> copied = arena.AllocSpan<std::uint8_t>(scratch.size());
    if (copied.empty())
    {
        return psx::SnapshotError::OversizedChunk;
    }
    core::MemoryCopy(copied.data(), scratch.data(), scratch.size());
    out_view = copied;
    return psx::SnapshotError::Ok;
}

psx::SnapshotError AddMachineSnapshotChunks(psx::SnapshotWriter& sink, std::uint32_t frame,
                                            const OverlayRegistry& overlays, psx::Console& console,
                                            const Game& game, psx::IVideo& video,
                                            std::vector<std::uint8_t>& scratch)
{
    const auto meta = psx::EncodeSnapshotMeta(
        {.image_count = static_cast<std::uint32_t>(overlays.All().size()), .frame = frame});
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
    (void)console.arenas.CaptureSnapshot(scratch);
    psx::SnapshotError err = sink.AddChunk(psx::kChunkRam, scratch);
    if (err == psx::SnapshotError::Ok)
    {
        err = sink.AddChunk(psx::kChunkLowRam, psx::LowGuestRam());
    }
    if (err == psx::SnapshotError::Ok && !game.resident_state.empty())
    {
        if (!CaptureResidentStateInto(game.resident_state, game.resident_pointers, overlays,
                                      scratch))
        {
            return psx::SnapshotError::InvalidPayload;
        }
        err = sink.AddChunk(psx::kChunkResident, scratch);
    }
    if (err == psx::SnapshotError::Ok)
    {
        err = AppendHardwareChunksTo(sink, console, video, scratch);
    }
    return err;
}

psx::SnapshotError Machine::SnapshotToArena(core::Arena& arena,
                                            std::span<const std::uint8_t>& out_view) const
{
    out_view = {};
    if (!CanSnapshot())
    {
        return psx::SnapshotError::NotAtBoundary;
    }
    if (psx::HasGpuTagHostFallback())
    {
        core::Log::Warn("state",
                        "rejecting snapshot: ordering-table tag fell back to a raw host pointer");
        return psx::SnapshotError::InvalidPayload;
    }
    const std::size_t mark = arena.Mark();
    const std::span<std::uint8_t> storage =
        arena.AllocSpan<std::uint8_t>(std::min(kMaxSnapshotWriteBytes, arena.Remaining()));
    psx::SnapshotWriter sink;
    if (!storage.empty())
    {
        sink.AttachBuffer(storage);
    }
    sink.Reset(m_vsync);
    std::vector<std::uint8_t> scratch;
    if (const psx::SnapshotError err =
            AddMachineSnapshotChunks(sink, static_cast<std::uint32_t>(m_frame), m_overlays,
                                     m_console, m_game, m_video, scratch);
        err != psx::SnapshotError::Ok)
    {
        arena.Rewind(mark);
        return err;
    }
    return FinishArenaSnapshot(arena, mark, storage, sink, scratch, out_view);
}

psx::SnapshotError Machine::Snapshot(std::vector<std::uint8_t>& out_bytes) const
{
    core::ScratchLease lease;
    lease.Acquire();
    core::ArenaScope scope(core::SharedScratchArena());
    std::span<const std::uint8_t> view;
    if (const psx::SnapshotError err = SnapshotToArena(core::SharedScratchArena(), view);
        err != psx::SnapshotError::Ok)
    {
        return err;
    }
    out_bytes.assign(view.begin(), view.end());
    return psx::SnapshotError::Ok;
}

psx::SnapshotError Machine::Restore(std::span<const std::uint8_t> bytes)
{
    if (!CanSnapshot())
    {
        return psx::SnapshotError::NotAtBoundary;
    }
    psx::SnapshotReader reader;
    if (const psx::SnapshotError err = psx::SnapshotReader::Open(bytes, reader);
        err != psx::SnapshotError::Ok)
    {
        return err;
    }
    const auto meta = reader.FindChunk(psx::kChunkMeta);
    const auto images = reader.FindChunk(psx::kChunkImages);
    const auto arenas = reader.FindChunk(psx::kChunkRam);
    std::uint32_t restored_frame = 0;
    std::vector<OverlayRegistry::InstalledImageRecord> records;
    if (!meta || !images || !arenas || meta->version != 1U || images->version != 1U ||
        arenas->version != 1U || arenas->data.size() != psx::MemoryArenas::SnapshotSize() ||
        !ValidateSnapshotMeta(meta->data, static_cast<std::uint32_t>(m_overlays.All().size()),
                              restored_frame) ||
        !m_overlays.ValidateImagesChunk(images->data, records) || !ValidateHardwareChunks(reader))
    {
        return psx::SnapshotError::InvalidPayload;
    }
    std::optional<psx::SnapshotChunkView> res;
    if (!m_game.resident_state.empty())
    {
        res = reader.FindChunk(psx::kChunkResident);
        if (!res || res->version != 1U ||
            !ValidateResidentStateFrom(m_game.resident_state, m_game.resident_pointers, res->data))
        {
            return psx::SnapshotError::InvalidPayload;
        }
    }
    if (res)
    {
        (void)RestoreResidentStateFrom(m_game.resident_state, m_game.resident_pointers, res->data);
    }
    m_overlays.ForgetAll();
    (void)m_console.arenas.RestoreSnapshot(arenas->data);
    m_overlays.RestoreInstalledImages(records);
    RestoreHardwareChunks(reader, m_console, m_video);
    psx::ClearGpuTagHostFallback();
    m_vsync = reader.Header().vsync_count;
    m_frame = static_cast<std::int64_t>(restored_frame);
    m_overlays.NotifyChanged();
    return psx::SnapshotError::Ok;
}

bool Machine::PlayLogoMovieImpl()
{
    if (m_skip_logo)
    {
        return true;
    }
    if (m_game.logo_movie_path.empty() || psx::AttachedDisc() == nullptr)
    {
        return false;
    }
    const ScopedExecGuard exec_guard(m_overlays, OverlayRegistry::kNoExecImage);
    const psx::LogoMovieSpec spec{
        .exe_path = m_game.logo_exe_path,
        .path = m_game.logo_movie_path,
        .sectors = m_game.logo_movie_sectors,
        .is_pal = m_game.is_pal,
    };
    return psx::PlayLogoMovie(*psx::AttachedDisc(), spec);
}

bool Machine::PlayLogoMovie()
{
    return s_active_machine != nullptr && s_active_machine->PlayLogoMovieImpl();
}

void Machine::OnFrameBoundary() {}

} // namespace machine

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    int Port_PlayLogoMovie(void)
    {
        return machine::Machine::PlayLogoMovie() ? 1 : 0;
    }

    void Port_OnFrameBoundary(void)
    {
        machine::Machine::OnFrameBoundary();
    }
}
// NOLINTEND(readability-identifier-naming)template <typename RestoreFn>
bool RestoreChunk(const psx::SnapshotReader& reader, const psx::ChunkId& id, RestoreFn restore)
{
    const auto chunk = reader.FindChunk(id);
    return !chunk || restore(chunk->data);
}

bool RestoreGraphicsChunks(const psx::SnapshotReader& reader, psx::IVideo& video)
{
    const auto vram = reader.FindChunk(psx::kChunkVram);
    const auto gpu = reader.FindChunk(psx::kChunkGpu);
    if (vram && gpu && !video.RestoreSnapshot(vram->data, gpu->data))
    {
        return false;
    }
    return RestoreChunk(reader, psx::kChunkGpuExt, psx::RestoreGpuGlobalsSnapshot);
}

bool RestoreHardwareChunks(const psx::SnapshotReader& reader, psx::Console& console,
                           psx::IVideo& video)
{
    return RestoreChunk(reader, psx::kChunkLowRam, psx::RestoreLowGuestRam) &&
           RestoreGraphicsChunks(reader, video) &&
           RestoreChunk(reader, psx::kChunkSpu, psx::RestoreSpuSnapshot) &&
           RestoreChunk(reader, psx::kChunkSnd, psx::RestoreSndSnapshot) &&
           RestoreChunk(reader, psx::kChunkCd, psx::RestoreCdSnapshot) &&
           RestoreChunk(reader, psx::kChunkXa,
                        [&console](auto bytes) { return console.xa.RestoreSnapshot(bytes); }) &&
           RestoreChunk(reader, psx::kChunkMemCard, [&console](auto bytes)
                        { return console.memcards.RestoreSnapshot(bytes); }) &&
           RestoreChunk(reader, psx::kChunkKernel, psx::RestoreVSyncSnapshot);
}

struct RestorePlan
{
    std::uint32_t frame = 0;
    std::vector<OverlayRegistry::InstalledImageRecord> records;
    std::optional<psx::SnapshotChunkView> resident;
    std::optional<psx::SnapshotChunkView> arenas;
};

bool PrepareRestore(const psx::SnapshotReader& reader, const Game& game,
                    const OverlayRegistry& overlays, RestorePlan& plan)
{
    const auto meta = reader.FindChunk(psx::kChunkMeta);
    const auto images = reader.FindChunk(psx::kChunkImages);
    plan.arenas = reader.FindChunk(psx::kChunkRam);
    if (!meta || !images || !plan.arenas || meta->version != 1U || images->version != 1U ||
        plan.arenas->version != 1U ||
        plan.arenas->data.size() != psx::MemoryArenas::SnapshotSize() ||
        !ValidateSnapshotMeta(meta->data, static_cast<std::uint32_t>(overlays.All().size()),
                              plan.frame) ||
        !overlays.ValidateImagesChunk(images->data, plan.records) ||
        !ValidateHardwareChunks(reader))
    {
        return false;
    }
    if (game.resident_state.empty())
    {
        return true;
    }
    plan.resident = reader.FindChunk(psx::kChunkResident);
    return plan.resident && plan.resident->version == 1U &&
           ValidateResidentStateFrom(game.resident_state, game.resident_pointers,
                                     plan.resident->data);
}

void ResetMachineSubsystems(psx::Console& console, psx::IVideo& video, const Game& game)
{
    console.arenas.Reset();
    console.events.Reset();
    console.xa.Reset();
    psx::ResetGuestRam();
    video.HardReset();
    psx::ResetGpuGlobals();
    psx::ClearGpuTagHostFallback();
    psx::ResetStubs();
    psx::SetPalVideoMode(game.is_pal);
    psx::InitSpu();
    psx::ResetAudioClock();
    if (game.cheats != nullptr && game.cheats->reset != nullptr)
    {
        game.cheats->reset();
    }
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

} // namespace

Machine::Machine(const Game& game, psx::IVideo& video)
    : m_prev_console(psx::SetActiveConsole(&m_console)), m_game(game), m_video(video),
      m_prev_video(psx::SetActiveVideo(&m_video)), m_overlays{game.overlays}
{
    s_active_machine = this;
}

Machine::~Machine()
{
    psx::ShutdownKernel();
    psx::SetProgramRunner(nullptr);
    m_console.Shutdown();
    if (s_active_machine == this)
    {
        s_active_machine = nullptr;
    }
    psx::SetActiveVideo(m_prev_video);
    psx::SetActiveConsole(m_prev_console);
}

void Machine::SetOnImagesChanged(OverlayRegistry::OnChangeFn fn, void* user)
{
    m_overlays.SetOnChange(fn, user);
}

void Machine::RunGameTrampoline()
{
    if (s_active_machine != nullptr)
    {
        psx::SeedKernelRam();
        s_active_machine->m_game.main();
    }
}

std::unique_ptr<Machine> Machine::Create(psx::IDiscSource& disc, const Game& game,
                                         psx::IVideo& video)
{
    if (s_active_machine != nullptr)
    {
        core::Log::Error("game", "cannot create a second live Machine in the same process");
        return nullptr;
    }
    if (game.main == nullptr)
    {
        core::Log::Error("game", "game descriptor has no entry point");
        return nullptr;
    }
    std::unique_ptr<Machine> machine{new Machine(game, video)};
    ResetMachineSubsystems(machine->m_console, machine->m_video, game);
    if (game.on_boot != nullptr && !game.on_boot(disc, machine->m_overlays))
    {
        return nullptr;
    }
    psx::SetProgramRunner(&RunProgram);
    if (!psx::AttachDisc(disc))
    {
        return nullptr;
    }
    if (!game.boot_exe.empty())
    {
        if (const auto exe = disc.Find(game.boot_exe))
        {
            const std::uint32_t exe_sectors =
                (exe->size + static_cast<std::uint32_t>(psx::kSectorSize) - 1U) /
                static_cast<std::uint32_t>(psx::kSectorSize);
            machine->m_console.cd.SetHeadLba(exe->lba + exe_sectors);
        }
    }
    if (!psx::StartGame(RunGameTrampoline))
    {
        core::Log::Error("game",
                         "cannot create the game's stack; free some memory and start again");
        return nullptr;
    }
    psx::ResetVSyncState();
    return machine;
}

VBlankStep Machine::RunVBlank(const Pads& pads)
{
    if (!m_running)
    {
        m_audio.clear();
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
            m_audio.clear();
            return {.vsync = m_vsync, .frame = m_frame, .presented = false, .running = false};
        }
        presented = true;
        ++m_frame;
    }

    psx::DeliverCdSectors();
    psx::RunKernelVBlank();
    psx::PumpAudioVBlank(m_audio);
    psx::ConsumeOneVBlank();
    m_vsync = psx::VSyncCount();
    return {.vsync = m_vsync, .frame = m_frame, .presented = presented, .running = m_running};
}

Machine::FrameInfo Machine::Frame() const
{
    FrameInfo info = m_video.GetFrameInfo();
    info.vsync = m_vsync;
    return info;
}

bool Machine::CanSnapshot() const
{
    return m_running && m_overlays.CanSnapshot() && psx::ActiveThreadIndex() == 0 &&
           psx::LastYieldMode() == kMainLoopYieldMode;
}

psx::SnapshotError FinishArenaSnapshot(core::Arena& arena, std::size_t mark,
                                       std::span<std::uint8_t> storage, psx::SnapshotWriter& sink,
                                       std::vector<std::uint8_t>& scratch,
                                       std::span<const std::uint8_t>& out_view)
{
    if (!storage.empty())
    {
        out_view = sink.FinishInPlace();
        const auto* const end_ptr = out_view.data() + out_view.size();
        const auto used = static_cast<std::size_t>(end_ptr - storage.data());
        arena.Rewind(mark + used);
        return psx::SnapshotError::Ok;
    }
    sink.FinishInto(scratch);
    const std::span<std::uint8_t> copied = arena.AllocSpan<std::uint8_t>(scratch.size());
    if (copied.empty())
    {
        return psx::SnapshotError::OversizedChunk;
    }
    core::MemoryCopy(copied.data(), scratch.data(), scratch.size());
    out_view = copied;
    return psx::SnapshotError::Ok;
}

psx::SnapshotError AddMachineSnapshotChunks(psx::SnapshotWriter& sink, std::uint32_t frame,
                                            const OverlayRegistry& overlays, psx::Console& console,
                                            const Game& game, psx::IVideo& video,
                                            std::vector<std::uint8_t>& scratch)
{
    const auto meta = psx::EncodeSnapshotMeta(
        {.image_count = static_cast<std::uint32_t>(overlays.All().size()), .frame = frame});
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
    (void)console.arenas.CaptureSnapshot(scratch);
    psx::SnapshotError err = sink.AddChunk(psx::kChunkRam, scratch);
    if (err == psx::SnapshotError::Ok)
    {
        err = sink.AddChunk(psx::kChunkLowRam, psx::LowGuestRam());
    }
    if (err == psx::SnapshotError::Ok && !game.resident_state.empty())
    {
        if (!CaptureResidentStateInto(game.resident_state, game.resident_pointers, overlays,
                                      scratch))
        {
            return psx::SnapshotError::InvalidPayload;
        }
        err = sink.AddChunk(psx::kChunkResident, scratch);
    }
    if (err == psx::SnapshotError::Ok)
    {
        err = AppendHardwareChunksTo(sink, console, video, scratch);
    }
    return err;
}

psx::SnapshotError Machine::SnapshotToArena(core::Arena& arena,
                                            std::span<const std::uint8_t>& out_view) const
{
    out_view = {};
    if (!CanSnapshot())
    {
        return psx::SnapshotError::NotAtBoundary;
    }
    if (psx::HasGpuTagHostFallback())
    {
        core::Log::Warn("state",
                        "rejecting snapshot: ordering-table tag fell back to a raw host pointer");
        return psx::SnapshotError::InvalidPayload;
    }
    const std::size_t mark = arena.Mark();
    const std::span<std::uint8_t> storage =
        arena.AllocSpan<std::uint8_t>(std::min(kMaxSnapshotWriteBytes, arena.Remaining()));
    psx::SnapshotWriter sink;
    if (!storage.empty())
    {
        sink.AttachBuffer(storage);
    }
    sink.Reset(m_vsync);
    std::vector<std::uint8_t> scratch;
    if (const psx::SnapshotError err =
            AddMachineSnapshotChunks(sink, static_cast<std::uint32_t>(m_frame), m_overlays,
                                     m_console, m_game, m_video, scratch);
        err != psx::SnapshotError::Ok)
    {
        arena.Rewind(mark);
        return err;
    }
    return FinishArenaSnapshot(arena, mark, storage, sink, scratch, out_view);
}

psx::SnapshotError Machine::Snapshot(std::vector<std::uint8_t>& out_bytes) const
{
    core::ScratchLease lease;
    lease.Acquire();
    core::ArenaScope scope(core::SharedScratchArena());
    std::span<const std::uint8_t> view;
    if (const psx::SnapshotError err = SnapshotToArena(core::SharedScratchArena(), view);
        err != psx::SnapshotError::Ok)
    {
        return err;
    }
    out_bytes.assign(view.begin(), view.end());
    return psx::SnapshotError::Ok;
}

psx::SnapshotError Machine::Restore(std::span<const std::uint8_t> bytes)
{
    if (!CanSnapshot())
    {
        return psx::SnapshotError::NotAtBoundary;
    }
    psx::SnapshotReader reader;
    if (const psx::SnapshotError err = psx::SnapshotReader::Open(bytes, reader);
        err != psx::SnapshotError::Ok)
    {
        return err;
    }
    RestorePlan plan;
    if (!PrepareRestore(reader, m_game, m_overlays, plan))
    {
        return psx::SnapshotError::InvalidPayload;
    }
    // A commit failure can leave partially restored state. Stop the machine rather than
    // allowing gameplay or another snapshot from that state. Validation failures above
    // leave the running machine untouched.
    const auto fail_restore = [this]()
    {
        m_running = false;
        m_audio.clear();
        core::Log::Error("state", "snapshot restore failed after mutation; restart required");
        return psx::SnapshotError::InvalidPayload;
    };
    if (plan.resident && !RestoreResidentStateFrom(m_game.resident_state, m_game.resident_pointers,
                                                   plan.resident->data))
    {
        return fail_restore();
    }
    m_overlays.ForgetAll();
    if (!plan.arenas || !m_console.arenas.RestoreSnapshot(plan.arenas->data))
    {
        return fail_restore();
    }
    m_overlays.RestoreInstalledImages(plan.records);
    if (!RestoreHardwareChunks(reader, m_console, m_video))
    {
        return fail_restore();
    }
    psx::ClearGpuTagHostFallback();
    m_vsync = reader.Header().vsync_count;
    m_frame = static_cast<std::int64_t>(plan.frame);
    m_overlays.NotifyChanged();
    return psx::SnapshotError::Ok;
}

bool Machine::PlayLogoMovieImpl()
{
    if (m_skip_logo)
    {
        return true;
    }
    if (m_game.logo_movie_path.empty() || psx::AttachedDisc() == nullptr)
    {
        return false;
    }
    const ScopedExecGuard exec_guard(m_overlays, OverlayRegistry::kNoExecImage);
    const psx::LogoMovieSpec spec{
        .exe_path = m_game.logo_exe_path,
        .path = m_game.logo_movie_path,
        .sectors = m_game.logo_movie_sectors,
        .is_pal = m_game.is_pal,
    };
    return psx::PlayLogoMovie(*psx::AttachedDisc(), spec);
}

bool Machine::PlayLogoMovie()
{
    return s_active_machine != nullptr && s_active_machine->PlayLogoMovieImpl();
}

void Machine::OnFrameBoundary() {}

} // namespace machine

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    int Port_PlayLogoMovie(void)
    {
        return machine::Machine::PlayLogoMovie() ? 1 : 0;
    }

    void Port_OnFrameBoundary(void)
    {
        machine::Machine::OnFrameBoundary();
    }
}
// NOLINTEND(readability-identifier-naming)
