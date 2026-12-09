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
#include "psx/snapshot.h"
#include "psx/spu.h"
#include "psx/video.h"
#include "psx/vsync.h"

#include "core/endian.h"
#include "core/hash.h"
#include "core/log.h"
#include "machine/game.h"
#include "machine/images.h"
#include "machine/overlay_registry.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <optional>
#include <span>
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

Machine* s_active_machine = nullptr;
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
    std::vector<std::uint8_t> arenas;
    std::vector<std::uint8_t> resident;
    std::vector<std::uint8_t> vram;
    std::vector<std::uint8_t> gpu;
    std::vector<std::uint8_t> spu;
    std::vector<std::uint8_t> snd;
    std::vector<std::uint8_t> cd;
    std::vector<std::uint8_t> vsync;
    std::vector<std::uint8_t> memcard;
    psx::SnapshotWriter writer;
};

SnapshotScratch s_snap_scratch;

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

std::size_t ResidentStateTotalBytes(std::span<const StateRegion> regions) noexcept
{
    std::size_t total = 0U;
    for (const StateRegion& region : regions)
    {
        total += region.size;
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
        const auto sz = static_cast<std::uint64_t>(region.size);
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
        if (region.ptr == nullptr || region.size == 0U)
        {
            continue;
        }
        const auto base = reinterpret_cast<std::uintptr_t>(region.ptr);
        if (dest_addr >= base && dest_addr - base <= region.size &&
            bsize <= region.size - (dest_addr - base))
        {
            const auto rel = static_cast<std::size_t>(dest_addr - base);
            std::memset(out.data() + region_offsets[i] + rel, 0, bsize);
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

void PackResidentPointerSlot(std::uint8_t* slot) noexcept
{
    std::uintptr_t raw = 0U;
    std::memcpy(&raw, slot, sizeof(raw));
    if (raw == 0U)
    {
        return;
    }
    const std::uint32_t guest = psx::PackableGuestAddress(reinterpret_cast<const void*>(raw));
    if (guest == 0U)
    {
        return;
    }
    if constexpr (sizeof(std::uintptr_t) == sizeof(std::uint64_t))
    {
        const std::uint64_t tagged =
            (kRelocPtrMagic << kRelocPtrShift) | static_cast<std::uint64_t>(guest);
        std::memcpy(slot, &tagged, sizeof(tagged));
    }
    else
    {
        const auto narrowed = static_cast<std::uintptr_t>(guest);
        std::memcpy(slot, &narrowed, sizeof(narrowed));
    }
}

void UnpackResidentPointerSlot(std::uint8_t* slot) noexcept
{
    if constexpr (sizeof(std::uintptr_t) == sizeof(std::uint64_t))
    {
        std::uint64_t val = 0U;
        std::memcpy(&val, slot, sizeof(val));
        if ((val >> kRelocPtrShift) != kRelocPtrMagic)
        {
            return;
        }
        const auto guest = static_cast<std::uint32_t>(val & kRelocGuestMask);
        std::uint8_t* const host = psx::HostPointer(guest);
        const auto ptr_val = reinterpret_cast<std::uintptr_t>(host);
        std::memcpy(slot, &ptr_val, sizeof(ptr_val));
    }
    else
    {
        std::uintptr_t raw = 0U;
        std::memcpy(&raw, slot, sizeof(raw));
        if (raw == 0U)
        {
            return;
        }
        if (std::uint8_t* const host = psx::HostPointer(static_cast<std::uint32_t>(raw));
            host != nullptr)
        {
            const auto ptr_val = reinterpret_cast<std::uintptr_t>(host);
            std::memcpy(slot, &ptr_val, sizeof(ptr_val));
        }
    }
}

void CaptureResidentStateInto(std::span<const StateRegion> regions,
                              std::span<const StatePointerSpan> pointers,
                              const OverlayRegistry& overlays, std::vector<std::uint8_t>& out)
{
    const ResidentStateGuard guard = ComputeResidentGuard(regions, pointers);
    out.resize(kResidentGuardBytes + ResidentStateTotalBytes(regions));
    std::memcpy(out.data(), &guard, kResidentGuardBytes);
    std::vector<std::size_t> offsets(regions.size(), 0U);
    std::size_t offset = kResidentGuardBytes;
    for (std::size_t i = 0; i < regions.size(); ++i)
    {
        offsets[i] = offset;
        const StateRegion& region = regions[i];
        if (region.ptr != nullptr && region.size > 0U)
        {
            std::memcpy(out.data() + offset, region.ptr, region.size);
        }
        offset += region.size;
    }
    ZeroInstalledDataBindings(regions, offsets, overlays, out);
    for (const StatePointerSpan& span : pointers)
    {
        if (span.region_index >= regions.size())
        {
            continue;
        }
        const std::size_t region_size = regions[span.region_index].size;
        const std::size_t region_off = offsets[span.region_index];
        for (std::uint32_t k = 0; k < span.count; ++k)
        {
            const std::size_t rel = static_cast<std::size_t>(span.base_offset) +
                                    (static_cast<std::size_t>(k) * span.stride);
            if (rel + sizeof(std::uintptr_t) <= region_size)
            {
                PackResidentPointerSlot(out.data() + region_off + rel);
            }
        }
    }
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
    std::memcpy(&stored, in.data(), kResidentGuardBytes);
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
    if (region.ptr == nullptr)
    {
        return;
    }
    auto* const base = static_cast<std::uint8_t*>(region.ptr);
    for (std::uint32_t k = 0; k < span.count; ++k)
    {
        const std::size_t rel = static_cast<std::size_t>(span.base_offset) +
                                (static_cast<std::size_t>(k) * span.stride);
        if (rel + sizeof(std::uintptr_t) <= region.size)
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
        if (region.ptr != nullptr && region.size > 0U)
        {
            std::memcpy(region.ptr, in.data() + offset, region.size);
        }
        offset += region.size;
    }
    for (const StatePointerSpan& span : pointers)
    {
        UnpackResidentPointerSpan(regions, span);
    }
    return true;
}

template <typename Sink>
psx::SnapshotError AddIfCaptured(Sink& sink, bool captured, const psx::ChunkId& id,
                                 const std::vector<std::uint8_t>& buf)
{
    return captured ? sink.AddChunk(id, buf) : psx::SnapshotError::Ok;
}

template <typename Sink>
psx::SnapshotError AppendHardwareChunksTo(Sink& sink, psx::Console& console, psx::IVideo& video)
{
    if (video.CaptureSnapshot(s_snap_scratch.vram, s_snap_scratch.gpu))
    {
        if (const auto err = sink.AddChunk(psx::kChunkVram, s_snap_scratch.vram);
            err != psx::SnapshotError::Ok)
        {
            return err;
        }
        if (const auto err = sink.AddChunk(psx::kChunkGpu, s_snap_scratch.gpu);
            err != psx::SnapshotError::Ok)
        {
            return err;
        }
    }
    const auto err_spu = AddIfCaptured(sink, psx::CaptureSpuSnapshot(s_snap_scratch.spu),
                                       psx::kChunkSpu, s_snap_scratch.spu);
    if (err_spu != psx::SnapshotError::Ok)
    {
        return err_spu;
    }
    const auto err_snd = AddIfCaptured(sink, psx::CaptureSndSnapshot(s_snap_scratch.snd),
                                       psx::kChunkSnd, s_snap_scratch.snd);
    if (err_snd != psx::SnapshotError::Ok)
    {
        return err_snd;
    }
    const auto err_cd = AddIfCaptured(sink, psx::CaptureCdSnapshot(s_snap_scratch.cd),
                                      psx::kChunkCd, s_snap_scratch.cd);
    if (err_cd != psx::SnapshotError::Ok)
    {
        return err_cd;
    }
    const auto err_mc = AddIfCaptured(sink, console.CaptureMemCardSnapshot(s_snap_scratch.memcard),
                                      psx::kChunkMemCard, s_snap_scratch.memcard);
    if (err_mc != psx::SnapshotError::Ok)
    {
        return err_mc;
    }
    if (!psx::CaptureVSyncSnapshot(s_snap_scratch.vsync))
    {
        return psx::SnapshotError::InvalidPayload;
    }
    return sink.AddChunk(psx::kChunkKernel, s_snap_scratch.vsync);
}

bool ValidateHardwareChunks(const psx::SnapshotArchive& archive) noexcept
{
    const psx::SnapshotChunk* vram = archive.FindChunk(psx::kChunkVram);
    const psx::SnapshotChunk* gpu = archive.FindChunk(psx::kChunkGpu);
    if ((vram != nullptr) != (gpu != nullptr))
    {
        return false;
    }
    if (const psx::SnapshotChunk* spu = archive.FindChunk(psx::kChunkSpu);
        spu != nullptr && spu->data.size() != psx::Spu::SnapshotSize())
    {
        return false;
    }
    if (const psx::SnapshotChunk* snd = archive.FindChunk(psx::kChunkSnd);
        snd != nullptr && !psx::ValidateSndSnapshot(snd->data))
    {
        return false;
    }
    if (const psx::SnapshotChunk* cd = archive.FindChunk(psx::kChunkCd);
        cd != nullptr && cd->data.size() != psx::CdDrive::SnapshotSize())
    {
        return false;
    }
    if (const psx::SnapshotChunk* krnl = archive.FindChunk(psx::kChunkKernel);
        krnl != nullptr && !psx::ValidateVSyncSnapshot(krnl->data))
    {
        return false;
    }
    if (const psx::SnapshotChunk* mcrd = archive.FindChunk(psx::kChunkMemCard);
        mcrd != nullptr && mcrd->data.size() != psx::MemoryCards::SnapshotSize())
    {
        return false;
    }
    return true;
}

void RestoreHardwareChunks(const psx::SnapshotArchive& archive, psx::Console& console,
                           psx::IVideo& video)
{
    const psx::SnapshotChunk* vram = archive.FindChunk(psx::kChunkVram);
    const psx::SnapshotChunk* gpu = archive.FindChunk(psx::kChunkGpu);
    if (vram != nullptr && gpu != nullptr)
    {
        (void)video.RestoreSnapshot(vram->data, gpu->data);
    }
    if (const psx::SnapshotChunk* spu = archive.FindChunk(psx::kChunkSpu); spu != nullptr)
    {
        (void)psx::RestoreSpuSnapshot(spu->data);
    }
    if (const psx::SnapshotChunk* snd = archive.FindChunk(psx::kChunkSnd); snd != nullptr)
    {
        (void)psx::RestoreSndSnapshot(snd->data);
    }
    if (const psx::SnapshotChunk* cd = archive.FindChunk(psx::kChunkCd); cd != nullptr)
    {
        (void)psx::RestoreCdSnapshot(cd->data);
    }
    if (const psx::SnapshotChunk* mcrd = archive.FindChunk(psx::kChunkMemCard); mcrd != nullptr)
    {
        (void)console.RestoreMemCardSnapshot(mcrd->data);
    }
    if (const psx::SnapshotChunk* krnl = archive.FindChunk(psx::kChunkKernel); krnl != nullptr)
    {
        (void)psx::RestoreVSyncSnapshot(krnl->data);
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

void Machine::SetOnImagesChanged(OverlayRegistry::OnChangeFn fn)
{
    m_on_images_changed = fn;
    m_overlays.SetOnChange(fn);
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
    machine->m_console.arenas.Reset();
    psx::InitSpu();
    psx::ResetAudioClock();
    if (game.on_boot != nullptr && !game.on_boot(disc, machine->m_overlays))
    {
        return nullptr;
    }
    psx::SetProgramRunner(&RunProgram);
    if (!psx::AttachDisc(disc))
    {
        return nullptr;
    }
    if (!psx::StartGame(RunGameTrampoline))
    {
        core::Log::Error("game",
                         "cannot create the game's stack; free some memory and start again");
        return nullptr;
    }
    psx::ResetVSyncState();
    s_frame_boundaries = 0;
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

bool Machine::SoftReset(psx::IDiscSource& disc)
{
    psx::ShutdownKernel();
    m_overlays.ForgetAll();
    m_overlays.SetActiveExecImage(std::nullopt);
    m_overlays.SetPendingTransferImage(std::nullopt);
    m_console.SoftReset();
    m_video.HardReset();
    psx::FlushSpuCdRing();
    psx::ResetAudioClock();
    m_audio.clear();
    if ((m_game.on_boot != nullptr && !m_game.on_boot(disc, m_overlays)) ||
        !psx::AttachDisc(disc) || !psx::StartGame(RunGameTrampoline))
    {
        return false;
    }
    psx::SetProgramRunner(&RunProgram);
    psx::ResetVSyncState();
    s_frame_boundaries = 0;
    m_vsync = 0;
    m_frame = 0;
    m_running = true;
    if (m_on_images_changed != nullptr)
    {
        m_on_images_changed(m_overlays);
    }
    return true;
}

bool Machine::CanSnapshot() const
{
    return m_overlays.CanSnapshot() && psx::ActiveThreadIndex() == 0 &&
           psx::LastYieldMode() == kMainLoopYieldMode;
}

template <typename Sink>
psx::SnapshotError PopulateSnapshotSink(Sink& sink, const Game& game,
                                        const OverlayRegistry& overlays, psx::Console& console,
                                        psx::IVideo& video, std::int64_t frame,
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
    (void)console.arenas.CaptureSnapshot(s_snap_scratch.arenas);
    if (const psx::SnapshotError err = sink.AddChunk(psx::kChunkRam, s_snap_scratch.arenas);
        err != psx::SnapshotError::Ok)
    {
        return err;
    }
    if (!game.resident_state.empty())
    {
        CaptureResidentStateInto(game.resident_state, game.resident_pointers, overlays,
                                 s_snap_scratch.resident);
        if (const psx::SnapshotError err =
                sink.AddChunk(psx::kChunkResident, s_snap_scratch.resident);
            err != psx::SnapshotError::Ok)
        {
            return err;
        }
    }
    return AppendHardwareChunksTo(sink, console, video);
}

psx::SnapshotError Machine::CaptureSnapshot(psx::SnapshotArchive& out,
                                            const SnapshotSlotMeta* extra_meta) const
{
    if (!CanSnapshot())
    {
        return psx::SnapshotError::NotAtBoundary;
    }
    psx::SnapshotArchive archive(m_vsync);
    if (const psx::SnapshotError err = PopulateSnapshotSink(archive, m_game, m_overlays, m_console,
                                                            m_video, m_frame, extra_meta);
        err != psx::SnapshotError::Ok)
    {
        return err;
    }
    out = std::move(archive);
    return psx::SnapshotError::Ok;
}

psx::SnapshotError Machine::Snapshot(std::vector<std::uint8_t>& out_bytes) const
{
    if (!CanSnapshot())
    {
        return psx::SnapshotError::NotAtBoundary;
    }
    s_snap_scratch.writer.Reset(m_vsync);
    if (const psx::SnapshotError err = PopulateSnapshotSink(
            s_snap_scratch.writer, m_game, m_overlays, m_console, m_video, m_frame, nullptr);
        err != psx::SnapshotError::Ok)
    {
        return err;
    }
    s_snap_scratch.writer.FinishInto(out_bytes);
    return psx::SnapshotError::Ok;
}

psx::SnapshotError Machine::Restore(std::span<const std::uint8_t> bytes)
{
    if (!CanSnapshot())
    {
        return psx::SnapshotError::NotAtBoundary;
    }
    psx::SnapshotArchive archive;
    if (const psx::SnapshotError err = psx::SnapshotArchive::Parse(bytes, archive);
        err != psx::SnapshotError::Ok)
    {
        return err;
    }
    return RestoreSnapshot(archive);
}

psx::SnapshotError Machine::RestoreSnapshot(const psx::SnapshotArchive& archive)
{
    if (!CanSnapshot())
    {
        return psx::SnapshotError::NotAtBoundary;
    }
    // Phase 1: Validate every chunk before mutating any live state (atomic restore).
    const psx::SnapshotChunk* meta = archive.FindChunk(psx::kChunkMeta);
    const psx::SnapshotChunk* images = archive.FindChunk(psx::kChunkImages);
    const psx::SnapshotChunk* arenas = archive.FindChunk(psx::kChunkRam);
    std::uint32_t restored_frame = 0;
    std::vector<OverlayRegistry::InstalledImageRecord> records;
    if (meta == nullptr || images == nullptr || arenas == nullptr ||
        arenas->data.size() != psx::MemoryArenas::SnapshotSize() ||
        !ValidateSnapshotMeta(meta->data, static_cast<std::uint32_t>(m_overlays.All().size()),
                              restored_frame) ||
        !m_overlays.ValidateImagesChunk(images->data, records) || !ValidateHardwareChunks(archive))
    {
        return psx::SnapshotError::InvalidPayload;
    }
    const psx::SnapshotChunk* res = nullptr;
    if (!m_game.resident_state.empty())
    {
        res = archive.FindChunk(psx::kChunkResident);
        if (res == nullptr ||
            !ValidateResidentStateFrom(m_game.resident_state, m_game.resident_pointers, res->data))
        {
            return psx::SnapshotError::InvalidPayload;
        }
    }

    if (res != nullptr)
    {
        (void)RestoreResidentStateFrom(m_game.resident_state, m_game.resident_pointers, res->data);
    }
    m_overlays.ForgetAll();
    (void)m_console.arenas.RestoreSnapshot(arenas->data);
    m_overlays.RestoreInstalledImages(records);
    RestoreHardwareChunks(archive, m_console, m_video);
    m_vsync = archive.Header().vsync_count;
    m_frame = static_cast<std::int64_t>(restored_frame);
    if (m_on_images_changed != nullptr)
    {
        m_on_images_changed(m_overlays);
    }
    return psx::SnapshotError::Ok;
}

bool Machine::PreviewSnapshotVisuals(const psx::SnapshotArchive& archive)
{
    const psx::SnapshotChunk* vram = archive.FindChunk(psx::kChunkVram);
    const psx::SnapshotChunk* gpu = archive.FindChunk(psx::kChunkGpu);
    psx::IVideo* video = psx::ActiveVideo();
    if (vram == nullptr || gpu == nullptr || video == nullptr)
    {
        return false;
    }
    return video->RestoreSnapshot(vram->data, gpu->data);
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

bool Machine::PlayLogoMovieImpl()
{
    if (m_game.logo_movie_path.empty() || psx::AttachedDisc() == nullptr)
    {
        return false;
    }
    const ScopedExecGuard exec_guard(m_overlays, OverlayRegistry::kNoExecImage);
    const psx::LogoMovieSpec spec{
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
