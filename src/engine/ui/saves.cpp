#include "engine/saves.h"

#include "psx/snapshot.h"
#include "psx/vsync.h"

#include "core/arena.h"
#include "core/fs.h"
#include "core/log.h"
#include "core/raii.h"
#include "core/rewind.h"
#include "engine/audio_out.h"
#include "engine/ui/internal.h"
#include "engine/ui/prompts.h"
#include "engine/ui/theme.h"
#include "engine/ui/views.h"
#include "engine/worker.h"
#include "frontend/host.h"
#include "frontend/video_sdl3.h"
#include "machine/machine.h"
#include "platform/platform.h"
#include <SDL3/SDL_gpu.h>
#include <SDL3/SDL_stdinc.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <format>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace engine::overlay_detail
{
namespace
{
constexpr std::uint64_t kRewindCaptureIntervalVBlanks = 180U;
constexpr int kTmYearBase = 1900;
constexpr std::size_t kShotNameBufSize = 48U;
constexpr std::size_t kRgbBpp = 3U;
constexpr std::size_t kRgbaBpp = 4U;
constexpr std::size_t kAlphaChannel = 3U;
constexpr std::uint8_t kOpaqueAlpha = 0xFFU;

void UploadSingleThumbnail(SDL_GPUCommandBuffer* cmd, std::size_t idx)
{
    OverlayState& ov = Ov();
    SaveSlotCard& card = ov.slots[idx];
    ov.slot_textures[idx].Reset();
    card.texture = nullptr;
    const SaveSlotSummary& sum = card.summary;
    const std::size_t pixels = static_cast<std::size_t>(sum.thumb_w) * sum.thumb_h;
    if (!sum.occupied || sum.corrupted || pixels == 0U || sum.thumb_rgb.size() < pixels * kRgbBpp)
    {
        return;
    }
    SDL_GPUTextureCreateInfo tex_info{};
    tex_info.type = SDL_GPU_TEXTURETYPE_2D;
    tex_info.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    tex_info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
    tex_info.width = sum.thumb_w;
    tex_info.height = sum.thumb_h;
    tex_info.layer_count_or_depth = 1;
    tex_info.num_levels = 1;
    ov.slot_textures[idx].Reset(ov.device, SDL_CreateGPUTexture(ov.device, &tex_info));
    card.texture = ov.slot_textures[idx].Get();
    if (card.texture == nullptr)
    {
        return;
    }
    const SDL_GPUTransferBufferCreateInfo tb_info{SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD,
                                                  static_cast<Uint32>(pixels * kRgbaBpp), 0};
    const GpuTransferBufferHandle tb(ov.device, SDL_CreateGPUTransferBuffer(ov.device, &tb_info));
    if (!tb)
    {
        return;
    }
    if (auto* mapped =
            static_cast<std::uint8_t*>(SDL_MapGPUTransferBuffer(ov.device, tb.Get(), false)))
    {
        for (std::size_t p = 0; p < pixels; ++p)
        {
            mapped[(p * kRgbaBpp) + 0U] = sum.thumb_rgb[(p * kRgbBpp) + 0U];
            mapped[(p * kRgbaBpp) + 1U] = sum.thumb_rgb[(p * kRgbBpp) + 1U];
            mapped[(p * kRgbaBpp) + 2U] = sum.thumb_rgb[(p * kRgbBpp) + 2U];
            mapped[(p * kRgbaBpp) + kAlphaChannel] = kOpaqueAlpha;
        }
        SDL_UnmapGPUTransferBuffer(ov.device, tb.Get());
        SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
        const SDL_GPUTextureTransferInfo src{tb.Get(), 0, sum.thumb_w, sum.thumb_h};
        const SDL_GPUTextureRegion dst{card.texture, 0, 0, 0, 0, 0, sum.thumb_w, sum.thumb_h, 1};
        SDL_UploadToGPUTexture(copy, &src, &dst, false);
        SDL_EndGPUCopyPass(copy);
    }
}

std::vector<std::uint8_t> CaptureSaveThumbnail()
{
    int cap_w = 0;
    int cap_h = 0;
    const core::UniqueMalloc<unsigned char> raw(frontend::AllocCapturedFrame(cap_w, cap_h));
    if (!raw)
    {
        return {};
    }
    const std::span<const std::uint8_t> rgb(
        raw.get(), static_cast<std::size_t>(cap_w) * static_cast<std::size_t>(cap_h) * kRgbBpp);
    return DownscaleRgb24(rgb, cap_w, cap_h, kSaveThumbWidth, kSaveThumbHeight);
}

psx::SnapshotError SerializeSaveSlot(const SnapshotSlotMeta& meta, std::vector<std::uint8_t>& out)
{
    std::vector<std::uint8_t> raw_snapshot;
    if (const psx::SnapshotError err = Ov().cfg.machine->Snapshot(raw_snapshot);
        err != psx::SnapshotError::Ok)
    {
        return err;
    }
    return AttachSlotMeta(raw_snapshot, meta, out);
}

void WriteScreenshotPng(const std::filesystem::path& path, int width, int height,
                        std::vector<std::uint8_t> pixels)
{
    const bool ok = core::EnsureParentDir(path) &&
                    frontend::SaveRgb24Png(path, pixels, width, 0, 0, width, height);
    if (ok)
    {
        core::Log::Info("video", "saved screenshot \"{}\"", path.string());
    }
    else
    {
        core::Log::Warn("video", "failed to save screenshot \"{}\"", path.string());
    }
}

#if BOF3_FEATURE_REWIND
void PreviewRewindCursor()
{
    OverlayState& ov = Ov();
    core::RewindBuffer* rewind = ActiveRewind();
    if (ov.cfg.machine == nullptr || rewind == nullptr || rewind->Size() == 0U)
    {
        return;
    }
    std::uint64_t vsync = 0;
    std::vector<std::uint8_t> bytes;
    if (!rewind->PeekAt(ov.rewind_cursor, vsync, bytes))
    {
        return;
    }
    (void)PreviewSnapshotVisuals(bytes, frontend::DefaultVideo());
}

void ConfirmRewindBar()
{
    OverlayState& ov = Ov();
    core::RewindBuffer* rewind = ActiveRewind();
    if (ov.cfg.machine == nullptr || rewind == nullptr || rewind->Size() == 0U)
    {
        CancelRewindBar();
        return;
    }
    std::uint64_t vsync = 0;
    std::vector<std::uint8_t> bytes;
    if (!rewind->PeekAt(ov.rewind_cursor, vsync, bytes) ||
        ov.cfg.machine->Restore(bytes) != psx::SnapshotError::Ok)
    {
        PushToast("Failed to restore rewind snapshot", theme::kDanger);
        CancelRewindBar();
        return;
    }
    if (ov.cfg.audio != nullptr)
    {
        ov.cfg.audio->ArmSmoothRamp();
    }
    const auto newest_vsync = rewind->VSyncAt(rewind->Size() - 1U).value_or(vsync);
    const float rewound_sec = VBlankSpanSeconds(vsync, newest_vsync);
    rewind->TruncateTo(ov.rewind_cursor + 1U);
    ov.last_rewind_vsync = vsync;
    ov.rewind_has_cancel = false;
    std::vector<std::uint8_t>().swap(ov.rewind_cancel_snap);
    CloseAllMenus();
    PushToast(std::format("Rewound -{:.1f}s", rewound_sec), theme::kAccent);
}

void StepRewindCursor(int dir)
{
    OverlayState& ov = Ov();
    const std::size_t count = RewindFrameCount();
    if (count == 0U)
    {
        return;
    }
    const std::size_t max_idx = count - 1U;
    if (dir < 0 && ov.rewind_cursor > 0U)
    {
        --ov.rewind_cursor;
        PreviewRewindCursor();
    }
    else if (dir > 0 && ov.rewind_cursor < max_idx)
    {
        ++ov.rewind_cursor;
        PreviewRewindCursor();
    }
}

void UpdateRewindScrubInput()
{
    OverlayState& ov = Ov();
    if (ov.mode != OverlayMode::RewindBar || RewindFrameCount() == 0U)
    {
        return;
    }
    const auto has = [&ov](ui::NavKey k) { return (ov.nav_fired & ui::Bit(k)) != 0U; };
    if (has(ui::NavKey::Left) || has(ui::NavKey::TabPrev))
    {
        StepRewindCursor(-1);
    }
    if (has(ui::NavKey::Right) || has(ui::NavKey::TabNext))
    {
        StepRewindCursor(1);
    }
    if (has(ui::NavKey::Confirm))
    {
        ConfirmRewindBar();
    }
    else if (has(ui::NavKey::Back))
    {
        CancelRewindBar();
    }
}
#endif

}

void ReleaseSlotTextures()
{
    OverlayState& ov = Ov();
    for (std::size_t i = 0; i < ov.slots.size(); ++i)
    {
        ov.slot_textures[i].Reset();
        ov.slots[i].texture = nullptr;
    }
}

void RefreshSlotSummaries()
{
    SharedDiskWorker().Flush();
    OverlayState& ov = Ov();
    for (int i = 0; i < kSaveStateSlotCount; ++i)
    {
        const int slot = i + 1;
        const auto idx = static_cast<std::size_t>(i);
        ov.slots[idx].summary = InspectSaveSlotFile(SaveStatePath(OverlayDataDir(), slot), slot);
        ov.slot_dirty[idx] = true;
    }
}

void UploadDirtyThumbnails(SDL_GPUCommandBuffer* cmd)
{
    OverlayState& ov = Ov();
    if (ov.device == nullptr || cmd == nullptr)
    {
        return;
    }
    for (std::size_t i = 0; i < ov.slots.size(); ++i)
    {
        if (ov.slot_dirty[i])
        {
            ov.slot_dirty[i] = false;
            UploadSingleThumbnail(cmd, i);
        }
    }
}

void DoSaveSlot(int slot)
{
    OverlayState& ov = Ov();
    if (ov.cfg.machine == nullptr || slot < 1 || slot > kSaveStateSlotCount)
    {
        return;
    }
    if (!ov.cfg.machine->CanSnapshot())
    {
        PushToast("Cannot save right now (mid-transfer or loading)", theme::kAccent);
        return;
    }
    std::vector<std::uint8_t> thumb = CaptureSaveThumbnail();
    const std::int64_t now_sec = core::WallClockSecondsPlatform();
    SnapshotSlotMeta meta{
        .frame = static_cast<std::uint32_t>(ov.cfg.machine->FrameCount()),
        .timestamp_sec = now_sec,
        .thumb_w = thumb.empty() ? 0U : kSaveThumbWidth,
        .thumb_h = thumb.empty() ? 0U : kSaveThumbHeight,
        .thumb_rgb = thumb,
    };
    std::vector<std::uint8_t> serialized;
    if (const psx::SnapshotError err = SerializeSaveSlot(meta, serialized);
        err != psx::SnapshotError::Ok)
    {
        PushToast(std::format("Save Slot {} failed: {}", slot, SnapshotErrorString(err)),
                  theme::kDanger);
        return;
    }
    const auto path = SaveStatePath(OverlayDataDir(), slot);
    std::string write_err;
    if (!WriteSnapshotBytes(path, std::move(serialized), &SharedDiskWorker(), &write_err))
    {
        PushToast(std::format("Save Slot {} failed: {}", slot, write_err), theme::kDanger);
        return;
    }
    const auto idx = static_cast<std::size_t>(slot - 1);
    ov.slots[idx].summary = SaveSlotSummary{.slot = slot,
                                            .occupied = true,
                                            .corrupted = false,
                                            .frame = meta.frame,
                                            .timestamp_sec = meta.timestamp_sec,
                                            .thumb_w = meta.thumb_w,
                                            .thumb_h = meta.thumb_h,
                                            .thumb_rgb = std::move(thumb)};
    ov.slot_dirty[idx] = true;
    PushToast(std::format("Saved State — Slot {}", slot), theme::kAccent);
}

void DoLoadSlot(int slot)
{
    OverlayState& ov = Ov();
    if (ov.cfg.machine == nullptr || slot < 1 || slot > kSaveStateSlotCount)
    {
        return;
    }
    if (!ov.cfg.machine->CanSnapshot())
    {
        PushToast("Cannot load right now (mid-transfer or loading)", theme::kAccent);
        return;
    }
    SharedDiskWorker().Flush();
    std::string err;
    const auto path = SaveStatePath(OverlayDataDir(), slot);
    const auto bytes = core::ReadFileBytes(path, &err);
    if (!bytes)
    {
        PushToast(std::format("Slot {} unreadable: {}", slot, err.empty() ? "not found" : err),
                  theme::kDanger);
        return;
    }
    if (const psx::SnapshotError rerr = ov.cfg.machine->Restore(*bytes);
        rerr != psx::SnapshotError::Ok)
    {
        PushToast(std::format("Load Slot {} failed: {}", slot, SnapshotErrorString(rerr)),
                  theme::kDanger);
        return;
    }
    if (ov.cfg.audio != nullptr)
    {
        ov.cfg.audio->ArmSmoothRamp();
    }
#if BOF3_FEATURE_REWIND
    if (core::RewindBuffer* rewind = ActiveRewind(); rewind != nullptr)
    {
        rewind->Clear();
    }
    ov.last_rewind_vsync = ov.cfg.machine->VSync();
#endif
    CloseAllMenus();
    PushToast(std::format("Loaded State — Slot {}", slot), theme::kAccent);
}

void DoDeleteSlot(int slot)
{
    OverlayState& ov = Ov();
    if (slot < 1 || slot > kSaveStateSlotCount)
    {
        return;
    }
    const auto path = SaveStatePath(OverlayDataDir(), slot);
    if (DeleteSaveSlotFile(path))
    {
        const auto idx = static_cast<std::size_t>(slot - 1);
        ov.slots[idx].summary = SaveSlotSummary{.slot = slot};
        ov.slot_dirty[idx] = true;
        PushToast(std::format("Deleted Slot {}", slot), theme::kAccent);
    }
}

void DoScreenshot()
{
    OverlayState& ov = Ov();
    if (OverlayDataDir().empty())
    {
        PushToast("Screenshot unavailable in memory-only mode", theme::kAccent);
        return;
    }
    int width = 0;
    int height = 0;
    const core::UniqueMalloc<unsigned char> rgb(
        frontend::AllocCapturedCompositeFrame(width, height));
    if (!rgb)
    {
        PushToast("Screenshot capture failed", theme::kDanger);
        return;
    }
    const std::size_t byte_count =
        static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * kRgbBpp;
    std::vector<std::uint8_t> pixels(rgb.get(), rgb.get() + byte_count);
    const auto now = static_cast<std::time_t>(core::WallClockSecondsPlatform());
    std::tm tm_val{};
    (void)core::LocalTimePlatform(now, tm_val);
    const std::string_view prefix = (ov.cfg.game != nullptr && !ov.cfg.game->config_name.empty())
                                        ? ov.cfg.game->config_name
                                        : std::string_view("shot");
    std::array<char, kShotNameBufSize> name{};
    (void)std::snprintf(name.data(), name.size(), "%.*s_%04d%02d%02d_%02d%02d%02d.png",
                        static_cast<int>(prefix.size()), prefix.data(),
                        tm_val.tm_year + kTmYearBase, tm_val.tm_mon + 1, tm_val.tm_mday,
                        tm_val.tm_hour, tm_val.tm_min, tm_val.tm_sec);
    const std::filesystem::path path = OverlayDataDir() / "screenshots" / name.data();
    if (SharedDiskWorker().EnqueueTask([path, width, height, px = std::move(pixels)]() mutable
                                       { WriteScreenshotPng(path, width, height, std::move(px)); }))
    {
        PushToast(std::format("Screenshot saved ({})", name.data()), theme::kAccent);
    }
    else
    {
        PushToast("Failed to queue screenshot", theme::kDanger);
    }
}

void OpenRewindBar()
{
#if BOF3_FEATURE_REWIND
    OverlayState& ov = Ov();
    if (ov.cfg.settings == nullptr || !ov.cfg.settings->rewind_enabled)
    {
        PushToast("Rewind is disabled in the Game menu", theme::kAccent);
        return;
    }
    if (ov.cfg.machine == nullptr || RewindFrameCount() == 0U)
    {
        PushToast("Rewind buffer is empty", theme::kAccent);
        return;
    }
    ov.rewind_has_cancel =
        (ov.cfg.machine->Snapshot(ov.rewind_cancel_snap) == psx::SnapshotError::Ok);
    ov.rewind_cursor = RewindFrameCount() - 1U;
    SetMode(OverlayMode::RewindBar);
    PreviewRewindCursor();
#endif
}

void CancelRewindBar()
{
#if BOF3_FEATURE_REWIND
    OverlayState& ov = Ov();
    if (ov.cfg.machine != nullptr && ov.rewind_has_cancel)
    {
        (void)PreviewSnapshotVisuals(ov.rewind_cancel_snap, frontend::DefaultVideo());
    }
    ov.rewind_has_cancel = false;
    std::vector<std::uint8_t>().swap(ov.rewind_cancel_snap);
#endif
    CloseAllMenus();
}

RewindBarViewData RewindView()
{
    RewindBarViewData bar;
#if BOF3_FEATURE_REWIND
    OverlayState& ov = Ov();
    UpdateRewindScrubInput();
    if (ov.mode != OverlayMode::RewindBar)
    {
        return bar;
    }
    const core::RewindBuffer* rewind = ActiveRewind();
    if (rewind == nullptr)
    {
        return bar;
    }
    const std::size_t n = rewind->Size();
    const auto cur_vsync = rewind->VSyncAt(ov.rewind_cursor).value_or(0U);
    const auto newest_vsync = n > 0U ? rewind->VSyncAt(n - 1U).value_or(cur_vsync) : 0U;
    bar.frame_count = n;
    bar.cursor = ov.rewind_cursor;
    bar.buffered_seconds = RewindBufferedSeconds();
    bar.offset_seconds = VBlankSpanSeconds(cur_vsync, newest_vsync);
#endif
    return bar;
}

void ApplyRewindView(const RewindBarViewData& bar)
{
#if BOF3_FEATURE_REWIND
    OverlayState& ov = Ov();
    if (bar.changed)
    {
        ov.rewind_cursor = bar.cursor;
        PreviewRewindCursor();
    }
    if (bar.confirm)
    {
        ConfirmRewindBar();
    }
    else if (bar.cancel)
    {
        CancelRewindBar();
    }
#else
    (void)bar;
#endif
}

float VBlankSpanSeconds(std::uint64_t from, std::uint64_t to)
{
    const float hz = psx::IsPalVideoMode() ? kPalVBlankHz : kNtscVBlankHz;
    return to > from ? static_cast<float>(to - from) / hz : 0.0F;
}

core::RewindBuffer* ActiveRewind()
{
#if BOF3_FEATURE_REWIND
    const OverlayState* ov = ActiveOverlay();
    return (ov != nullptr && ov->cfg.rewind_buffer) ? ov->cfg.rewind_buffer() : nullptr;
#else
    return nullptr;
#endif
}

std::size_t RewindFrameCount()
{
#if BOF3_FEATURE_REWIND
    const core::RewindBuffer* rewind = ActiveRewind();
    return rewind != nullptr ? rewind->Size() : 0U;
#else
    return 0U;
#endif
}

float RewindBufferedSeconds()
{
#if BOF3_FEATURE_REWIND
    const core::RewindBuffer* rewind = ActiveRewind();
    const std::size_t n = rewind != nullptr ? rewind->Size() : 0U;
    if (n < 2U)
    {
        return 0.0F;
    }
    const auto oldest = rewind->VSyncAt(0U).value_or(0U);
    return VBlankSpanSeconds(oldest, rewind->VSyncAt(n - 1U).value_or(oldest));
#else
    return 0.0F;
#endif
}

void MaybeCaptureRewindSnapshot()
{
#if BOF3_FEATURE_REWIND
    OverlayState& ov = Ov();
    core::RewindBuffer* rewind = ActiveRewind();
    if (ov.cfg.machine == nullptr || ov.cfg.settings == nullptr || rewind == nullptr ||
        !ov.cfg.settings->rewind_enabled || ov.mode != OverlayMode::Hidden)
    {
        return;
    }
    const std::uint64_t vsync = ov.cfg.machine->VSync();
    if (vsync < ov.last_rewind_vsync + kRewindCaptureIntervalVBlanks ||
        !ov.cfg.machine->CanSnapshot())
    {
        return;
    }
    core::ScratchLease lease;
    lease.Acquire();
    core::ArenaScope scope(core::SharedScratchArena());
    std::span<const std::uint8_t> snap;
    if (ov.cfg.machine->SnapshotToArena(core::SharedScratchArena(), snap) == psx::SnapshotError::Ok)
    {
        (void)rewind->Push(vsync, snap);
        ov.last_rewind_vsync = vsync;
    }
#endif
}

}
