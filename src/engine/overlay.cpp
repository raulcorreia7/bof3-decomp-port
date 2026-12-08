#include "engine/overlay.h"

#include "psx/backend.h"
#include "psx/cd.h"
#include "psx/disc_source.h"
#include "psx/snapshot.h"

#include "core/fs.h"
#include "core/log.h"
#include "engine/disk_worker.h"
#include "engine/keybindings.h"
#include "engine/options.h"
#include "engine/overlay_views.h"
#include "engine/save_states.h"
#include "engine/ui_fonts.h"
#include "engine/ui_theme.h"
#include "input_state.h"
#include "machine.h"
#include "window_state.h"
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_gpu.h>
#include <SDL3/SDL_pixels.h>
#include <SDL3/SDL_scancode.h>
#include <SDL3/SDL_surface.h>
#include <SDL3/SDL_timer.h>
#include <SDL3/SDL_video.h>
#include <imgui.h>
#include <imgui_impl_sdl3.h>
#include <imgui_impl_sdlgpu3.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <format>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace engine
{
namespace
{
constexpr float kFadeSpeedPerSec = 9.0F;
constexpr float kToastDurationSec = 2.6F;
constexpr std::size_t kMaxToasts = 4U;
constexpr std::uint64_t kRewindCaptureIntervalVBlanks = 60U;
constexpr unsigned kUncappedFastForwardSubsteps = 4U;
constexpr float kMaxContentWidth = 920.0F;
constexpr float kCompactTopBarHeight = 52.0F;
constexpr float kCompactTopPadX = 12.0F;
constexpr float kCompactTopPadY = 8.0F;
constexpr float kCompactTopBtnH = 34.0F;
constexpr int kMetricsHudModeCount = 3;
constexpr float kNtscVBlanksPerSec = 59.94F;
constexpr float kBytesPerMb = 1024.0F * 1024.0F;
constexpr std::size_t kMbBytes = std::size_t{1024U} * 1024U;
constexpr float kRailWidth = 236.0F;
constexpr float kNavBtnHeight = 40.0F;
constexpr float kContentPadX = 28.0F;
constexpr float kContentPadY = 22.0F;
constexpr float kRailPadX = 16.0F;
constexpr float kRailPadY = 20.0F;
constexpr float kModalWidth = 420.0F;
constexpr float kScrubRepeatDelaySec = 0.25F;
constexpr float kScrubRepeatStepSec = 0.05F;
constexpr float kHalf = 0.5F;
constexpr int kTmYearBase = 1900;
constexpr std::size_t kShotNameBufSize = 48U;
constexpr std::size_t kRgbBpp = 3U;
constexpr std::size_t kRgbaBpp = 4U;
constexpr std::size_t kAlphaChannel = 3U;
constexpr std::uint8_t kOpaqueAlpha = 0xFFU;
constexpr float kDefaultFrameDtSec = 1.0F / 60.0F;
constexpr float kMaxFrameDtSec = 0.1F;
constexpr float kNsToSec = 1.0e-9F;
constexpr float kMinVisibleAlpha = 0.01F;
constexpr float kSystemCardPad = 16.0F;
constexpr float kSystemCardRounding = 12.0F;
constexpr float kSectionGap = 6.0F;
constexpr float kModalGap = 12.0F;

enum class OverlayTab : std::uint8_t
{
    Resume = 0,
    SaveStates = 1,
    Video = 2,
    Audio = 3,
    Controls = 4,
    Performance = 5,
    System = 6,
    Count = 7,
};

enum class RadialAction : std::uint8_t
{
    Resume = 0,
    QuickSave = 1,
    QuickLoad = 2,
    Rewind = 3,
    FastForward = 4,
    Screenshot = 5,
    VideoSettings = 6,
    Controls = 7,
};

constexpr std::array<const char*, static_cast<std::size_t>(OverlayTab::Count)> kTabNames = {
    "Resume Game", "Save States", "Video", "Audio", "Controls & Help", "Performance", "System",
};

enum class OverlayMode : std::uint8_t
{
    Hidden,
    MainMenu,
    RewindBar,
    Radial,
    QuickPause,
};

struct OverlayState
{
    OverlayConfig cfg;
    bool installed = false;
    bool gpu_ready = false;
    SDL_Window* window = nullptr;
    SDL_GPUDevice* device = nullptr;
    UiFonts fonts{};

    psx::OverlayGpuInitFn prev_init = nullptr;
    psx::OverlayGpuPrepareFn prev_prepare = nullptr;
    psx::OverlayGpuRenderFn prev_render = nullptr;
    psx::OverlayFrameFn prev_frame = nullptr;
    psx::OverlaySdlEventFn prev_event = nullptr;
    psx::OverlayDestroyFn prev_destroy = nullptr;

    OverlayMode mode = OverlayMode::Hidden;
    OverlayTab tab = OverlayTab::SaveStates;
    float menu_alpha = 0.0F;
    bool window_focused = true;
    bool focus_paused = false;
    bool fast_forward_toggled = false;
    bool fast_forward_active = false;
    bool confirm_reset_open = false;

    int active_slot = 1;
    std::array<SaveSlotCard, kSaveStateSlotCount> slots{};
    std::array<bool, kSaveStateSlotCount> slot_dirty{};

    Keybindings bindings = DefaultKeybindings();
    RebindState rebind{};
    RadialMenuState radial{};
    RuntimeMetrics metrics{};
    std::vector<OsdToast> toasts;

    psx::RewindBuffer rewind{psx::RewindConfig{}};
    std::vector<std::uint8_t> rewind_scratch;
    std::uint64_t last_rewind_vsync = 0;
    psx::SnapshotArchive rewind_cancel_snap;
    bool rewind_has_cancel = false;
    std::size_t rewind_cursor = 0;
    float scrub_repeat_timer = 0.0F;
    int scrub_dir = 0;

    std::uint64_t last_tick_ns = 0;
    bool prev_radial_held = false;
    bool prev_circle_down = false;
    bool prev_l1_down = false;
    bool prev_r1_down = false;
    bool prev_start_down = false;
    bool last_input_gamepad = false;
    bool focus_first_item = false;
};

OverlayState s_ov;

bool IsInteractiveMode(OverlayMode mode)
{
    return mode == OverlayMode::MainMenu || mode == OverlayMode::RewindBar ||
           mode == OverlayMode::Radial;
}

bool ActionHit(std::uint32_t mask, InputAction action)
{
    return (mask & (1U << static_cast<std::size_t>(action))) != 0U;
}

void PushToast(std::string text, ImVec4 accent = theme::kAccent)
{
    s_ov.toasts.push_back(OsdToast{
        .text = std::move(text),
        .accent = accent,
        .remaining_sec = kToastDurationSec,
        .total_sec = kToastDurationSec,
    });
    if (s_ov.toasts.size() > kMaxToasts)
    {
        s_ov.toasts.erase(s_ov.toasts.begin());
    }
}

void SyncEffectiveAudio()
{
    if (s_ov.cfg.settings == nullptr)
    {
        return;
    }
    const Settings& st = *s_ov.cfg.settings;
    const bool ff_mute = s_ov.fast_forward_active && st.mute_fast_forward;
    const bool focus_mute = !s_ov.window_focused && st.mute_on_focus_loss;
    psx::SetAudioVolume(st.volume);
    psx::SetAudioMuted(st.muted || ff_mute || focus_mute);
    psx::SetAudioPaused(OverlayIsPaused());
}

void SyncEffectiveVsync()
{
    if (s_ov.cfg.settings == nullptr)
    {
        return;
    }
    const bool uncapped_ff = s_ov.fast_forward_active &&
                             s_ov.cfg.settings->fast_forward_speed == kUncappedFastForwardSpeed;
    psx::SetVsyncMode(uncapped_ff ? psx::kVsyncLimitless : s_ov.cfg.settings->vsync_mode);
}

void SaveCurrentSettings()
{
    if (s_ov.cfg.settings == nullptr)
    {
        return;
    }
    ApplyRuntimeSettings(*s_ov.cfg.settings);
    SyncEffectiveAudio();
    SyncEffectiveVsync();
    const std::size_t want_bytes =
        static_cast<std::size_t>(s_ov.cfg.settings->rewind_buffer_mb) * kMbBytes;
    if (!s_ov.cfg.settings->rewind_enabled)
    {
        s_ov.rewind.Clear();
    }
    else if (s_ov.metrics.rewind_budget_mb !=
             static_cast<float>(s_ov.cfg.settings->rewind_buffer_mb))
    {
        s_ov.rewind = psx::RewindBuffer(psx::RewindConfig{.max_memory_bytes = want_bytes});
        s_ov.metrics.rewind_budget_mb = static_cast<float>(s_ov.cfg.settings->rewind_buffer_mb);
    }
    (void)SaveSettings(s_ov.cfg.settings_file, *s_ov.cfg.settings);
}

void SaveCurrentKeybindings()
{
    ApplyKeybindings(s_ov.bindings);
    (void)SaveKeybindingsFile(s_ov.cfg.settings_file, s_ov.bindings);
}

void ReleaseSlotTextures()
{
    if (s_ov.device == nullptr)
    {
        return;
    }
    for (SaveSlotCard& card : s_ov.slots)
    {
        if (card.texture != nullptr)
        {
            SDL_ReleaseGPUTexture(s_ov.device, card.texture);
            card.texture = nullptr;
        }
    }
}

void RefreshSlotSummaries()
{
    SharedDiskWorker().Flush();
    for (int i = 0; i < kSaveStateSlotCount; ++i)
    {
        const int slot = i + 1;
        const auto idx = static_cast<std::size_t>(i);
        s_ov.slots[idx].summary = InspectSaveSlotFile(SaveStatePath(s_ov.cfg.save_dir, slot), slot);
        s_ov.slot_dirty[idx] = true;
    }
}

void UploadSingleThumbnail(SDL_GPUCommandBuffer* cmd, SaveSlotCard& card)
{
    if (card.texture != nullptr)
    {
        SDL_ReleaseGPUTexture(s_ov.device, card.texture);
        card.texture = nullptr;
    }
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
    card.texture = SDL_CreateGPUTexture(s_ov.device, &tex_info);
    if (card.texture == nullptr)
    {
        return;
    }
    const SDL_GPUTransferBufferCreateInfo tb_info{SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD,
                                                  static_cast<Uint32>(pixels * kRgbaBpp), 0};
    SDL_GPUTransferBuffer* tb = SDL_CreateGPUTransferBuffer(s_ov.device, &tb_info);
    if (tb == nullptr)
    {
        return;
    }
    if (auto* mapped = static_cast<std::uint8_t*>(SDL_MapGPUTransferBuffer(s_ov.device, tb, false)))
    {
        for (std::size_t p = 0; p < pixels; ++p)
        {
            mapped[(p * kRgbaBpp) + 0U] = sum.thumb_rgb[(p * kRgbBpp) + 0U];
            mapped[(p * kRgbaBpp) + 1U] = sum.thumb_rgb[(p * kRgbBpp) + 1U];
            mapped[(p * kRgbaBpp) + 2U] = sum.thumb_rgb[(p * kRgbBpp) + 2U];
            mapped[(p * kRgbaBpp) + kAlphaChannel] = kOpaqueAlpha;
        }
        SDL_UnmapGPUTransferBuffer(s_ov.device, tb);
        SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
        const SDL_GPUTextureTransferInfo src{tb, 0, sum.thumb_w, sum.thumb_h};
        const SDL_GPUTextureRegion dst{card.texture, 0, 0, 0, 0, 0, sum.thumb_w, sum.thumb_h, 1};
        SDL_UploadToGPUTexture(copy, &src, &dst, false);
        SDL_EndGPUCopyPass(copy);
    }
    SDL_ReleaseGPUTransferBuffer(s_ov.device, tb);
}

void UploadDirtyThumbnails(SDL_GPUCommandBuffer* cmd)
{
    if (s_ov.device == nullptr || cmd == nullptr)
    {
        return;
    }
    for (std::size_t i = 0; i < s_ov.slots.size(); ++i)
    {
        if (s_ov.slot_dirty[i])
        {
            s_ov.slot_dirty[i] = false;
            UploadSingleThumbnail(cmd, s_ov.slots[i]);
        }
    }
}

void SetMode(OverlayMode next)
{
    s_ov.mode = next;
    s_ov.radial.open = (next == OverlayMode::Radial);
    if (next != OverlayMode::Radial)
    {
        s_ov.radial.speed_ring = false;
    }
    if (next == OverlayMode::MainMenu)
    {
        s_ov.focus_first_item = true;
    }
    if (next != OverlayMode::MainMenu)
    {
        s_ov.rebind.Cancel();
        s_ov.confirm_reset_open = false;
    }
    SetInputLayer(IsInteractiveMode(next) ? InputLayer::Overlay : InputLayer::Game);
    SyncEffectiveAudio();
}

void OpenMenuOnTab(OverlayTab tab)
{
    s_ov.tab = tab;
    s_ov.bindings = CurrentKeybindings();
    RefreshSlotSummaries();
    SetMode(OverlayMode::MainMenu);
}

void CloseAllMenus()
{
    SetMode(OverlayMode::Hidden);
}

std::vector<std::uint8_t> CaptureSaveThumbnail()
{
    int cap_w = 0;
    int cap_h = 0;
    unsigned char* raw = psx::AllocCapturedFrame(cap_w, cap_h);
    if (raw == nullptr)
    {
        return {};
    }
    const std::span<const std::uint8_t> rgb(raw, static_cast<std::size_t>(cap_w) *
                                                     static_cast<std::size_t>(cap_h) * kRgbBpp);
    std::vector<std::uint8_t> thumb =
        DownscaleRgb24(rgb, cap_w, cap_h, kSaveThumbWidth, kSaveThumbHeight);
    std::free(raw);
    return thumb;
}

psx::SnapshotError SerializeSaveSlot(const SnapshotSlotMeta& meta, std::vector<std::uint8_t>& out)
{
    psx::SnapshotArchive archive;
    if (const psx::SnapshotError err = s_ov.cfg.machine->CaptureSnapshot(archive, &meta);
        err != psx::SnapshotError::Ok)
    {
        return err;
    }
    return archive.Serialize(out);
}

void DoSaveSlot(int slot)
{
    if (s_ov.cfg.machine == nullptr || slot < 1 || slot > kSaveStateSlotCount)
    {
        return;
    }
    if (!s_ov.cfg.machine->CanSnapshot())
    {
        PushToast("Cannot save right now (mid-transfer or loading)", theme::kAccent);
        return;
    }
    std::vector<std::uint8_t> thumb = CaptureSaveThumbnail();
    const auto now_sec = std::chrono::duration_cast<std::chrono::seconds>(
                             std::chrono::system_clock::now().time_since_epoch())
                             .count();
    SnapshotSlotMeta meta{
        .frame = static_cast<std::uint32_t>(s_ov.cfg.machine->FrameCount()),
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
    const auto path = SaveStatePath(s_ov.cfg.save_dir, slot);
    if (!SharedDiskWorker().EnqueueAtomicWrite(path, std::move(serialized)))
    {
        PushToast(std::format("Save Slot {} failed: disk queue full", slot), theme::kDanger);
        return;
    }
    const auto idx = static_cast<std::size_t>(slot - 1);
    s_ov.slots[idx].summary = SaveSlotSummary{.slot = slot,
                                              .occupied = true,
                                              .corrupted = false,
                                              .frame = meta.frame,
                                              .timestamp_sec = meta.timestamp_sec,
                                              .thumb_w = meta.thumb_w,
                                              .thumb_h = meta.thumb_h,
                                              .thumb_rgb = std::move(thumb)};
    s_ov.slot_dirty[idx] = true;
    PushToast(std::format("Saved State — Slot {}", slot), theme::kAccent);
}

void DoLoadSlot(int slot)
{
    if (s_ov.cfg.machine == nullptr || slot < 1 || slot > kSaveStateSlotCount)
    {
        return;
    }
    if (!s_ov.cfg.machine->CanSnapshot())
    {
        PushToast("Cannot load right now (mid-transfer or loading)", theme::kAccent);
        return;
    }
    SharedDiskWorker().Flush();
    psx::SnapshotArchive archive;
    std::string err;
    const auto path = SaveStatePath(s_ov.cfg.save_dir, slot);
    if (ReadSaveSlotArchive(path, archive, err) != psx::SnapshotError::Ok)
    {
        PushToast(std::format("Slot {} unreadable: {}", slot, err), theme::kDanger);
        return;
    }
    if (const psx::SnapshotError rerr = s_ov.cfg.machine->RestoreSnapshot(archive);
        rerr != psx::SnapshotError::Ok)
    {
        PushToast(std::format("Load Slot {} failed: {}", slot, SnapshotErrorString(rerr)),
                  theme::kDanger);
        return;
    }
    s_ov.rewind.Clear();
    s_ov.last_rewind_vsync = s_ov.cfg.machine->VSync();
    CloseAllMenus();
    PushToast(std::format("Loaded State — Slot {}", slot), theme::kAccent);
}

void DoDeleteSlot(int slot)
{
    if (slot < 1 || slot > kSaveStateSlotCount)
    {
        return;
    }
    SharedDiskWorker().Flush();
    const auto path = SaveStatePath(s_ov.cfg.save_dir, slot);
    if (DeleteSaveSlotFile(path))
    {
        const auto idx = static_cast<std::size_t>(slot - 1);
        s_ov.slots[idx].summary = SaveSlotSummary{.slot = slot};
        s_ov.slot_dirty[idx] = true;
        PushToast(std::format("Deleted Slot {}", slot), theme::kAccent);
    }
}

void WriteScreenshotPng(const std::filesystem::path& path, int width, int height,
                        std::vector<std::uint8_t> pixels)
{
    const bool dir_ok = core::EnsureParentDir(path);
    SDL_Surface* surf =
        dir_ok ? SDL_CreateSurfaceFrom(width, height, SDL_PIXELFORMAT_RGB24, pixels.data(),
                                       width * static_cast<int>(kRgbBpp))
               : nullptr;
    const bool ok = surf != nullptr && SDL_SavePNG(surf, path.string().c_str());
    SDL_DestroySurface(surf);
    if (ok)
    {
        core::Log::Info("video", "saved screenshot \"{}\"", path.string());
    }
    else
    {
        core::Log::Warn("video", "failed to save screenshot \"{}\"", path.string());
    }
}

void DoScreenshot()
{
    if (s_ov.cfg.save_dir.empty())
    {
        PushToast("Screenshot unavailable in memory-only mode", theme::kAccent);
        return;
    }
    int width = 0;
    int height = 0;
    unsigned char* rgb = psx::AllocCapturedFrame(width, height);
    if (rgb == nullptr)
    {
        PushToast("Screenshot capture failed", theme::kDanger);
        return;
    }
    const std::size_t byte_count =
        static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * kRgbBpp;
    std::vector<std::uint8_t> pixels(rgb, rgb + byte_count);
    std::free(rgb);
    const std::time_t now = std::time(nullptr);
    std::tm tm_val{};
#ifdef _WIN32
    (void)localtime_s(&tm_val, &now);
#else
    (void)localtime_r(&now, &tm_val);
#endif
    const std::string_view prefix =
        (s_ov.cfg.game != nullptr && !s_ov.cfg.game->config_name.empty())
            ? s_ov.cfg.game->config_name
            : std::string_view("shot");
    std::array<char, kShotNameBufSize> name{};
    (void)std::snprintf(name.data(), name.size(), "%.*s_%04d%02d%02d_%02d%02d%02d.png",
                        static_cast<int>(prefix.size()), prefix.data(),
                        tm_val.tm_year + kTmYearBase, tm_val.tm_mon + 1, tm_val.tm_mday,
                        tm_val.tm_hour, tm_val.tm_min, tm_val.tm_sec);
    const std::filesystem::path path = s_ov.cfg.save_dir / "screenshots" / name.data();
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

void PreviewRewindCursor()
{
    if (s_ov.cfg.machine == nullptr || s_ov.rewind.Size() == 0U)
    {
        return;
    }
    std::uint64_t vsync = 0;
    std::vector<std::uint8_t> bytes;
    if (!s_ov.rewind.PeekAt(s_ov.rewind_cursor, vsync, bytes))
    {
        return;
    }
    psx::SnapshotArchive archive;
    if (psx::SnapshotArchive::Parse(bytes, archive) == psx::SnapshotError::Ok)
    {
        (void)Machine::PreviewSnapshotVisuals(archive);
    }
}

void OpenRewindBar()
{
    if (s_ov.cfg.settings == nullptr || !s_ov.cfg.settings->rewind_enabled)
    {
        PushToast("Rewind is disabled in System settings", theme::kAccent);
        return;
    }
    if (s_ov.cfg.machine == nullptr || s_ov.rewind.Size() == 0U)
    {
        PushToast("Rewind buffer is empty", theme::kAccent);
        return;
    }
    s_ov.rewind_has_cancel =
        (s_ov.cfg.machine->CaptureSnapshot(s_ov.rewind_cancel_snap) == psx::SnapshotError::Ok);
    s_ov.rewind_cursor = s_ov.rewind.Size() - 1U;
    s_ov.scrub_dir = 0;
    s_ov.scrub_repeat_timer = 0.0F;
    SetMode(OverlayMode::RewindBar);
    PreviewRewindCursor();
}

void CancelRewindBar()
{
    if (s_ov.cfg.machine != nullptr && s_ov.rewind_has_cancel)
    {
        (void)Machine::PreviewSnapshotVisuals(s_ov.rewind_cancel_snap);
    }
    s_ov.rewind_has_cancel = false;
    CloseAllMenus();
}

void ConfirmRewindBar()
{
    if (s_ov.cfg.machine == nullptr || s_ov.rewind.Size() == 0U)
    {
        CancelRewindBar();
        return;
    }
    std::uint64_t vsync = 0;
    std::vector<std::uint8_t> bytes;
    psx::SnapshotArchive archive;
    if (!s_ov.rewind.PeekAt(s_ov.rewind_cursor, vsync, bytes) ||
        psx::SnapshotArchive::Parse(bytes, archive) != psx::SnapshotError::Ok ||
        s_ov.cfg.machine->RestoreSnapshot(archive) != psx::SnapshotError::Ok)
    {
        PushToast("Failed to restore rewind snapshot", theme::kDanger);
        CancelRewindBar();
        return;
    }
    const auto newest_vsync = s_ov.rewind.VSyncAt(s_ov.rewind.Size() - 1U).value_or(vsync);
    const float rewound_sec =
        static_cast<float>(newest_vsync >= vsync ? newest_vsync - vsync : 0U) / kNtscVBlanksPerSec;
    s_ov.rewind.TruncateTo(s_ov.rewind_cursor + 1U);
    s_ov.last_rewind_vsync = vsync;
    s_ov.rewind_has_cancel = false;
    CloseAllMenus();
    PushToast(std::format("Rewound -{:.1f}s", rewound_sec), theme::kAccent);
}

std::string FormatFastForwardLabel(unsigned speed)
{
    return speed == kUncappedFastForwardSpeed ? std::string("Fast-Forward Max")
                                              : std::format("Fast-Forward {}x", speed);
}

void ApplyRadialSpeedSelection(int index)
{
    static constexpr std::array<unsigned, 6> kSpeeds = {1U, 2U, 3U,
                                                        4U, 8U, kUncappedFastForwardSpeed};
    if (s_ov.cfg.settings == nullptr || index < 0 || std::cmp_greater_equal(index, kSpeeds.size()))
    {
        CloseAllMenus();
        return;
    }
    const unsigned chosen = kSpeeds[static_cast<std::size_t>(index)];
    CloseAllMenus();
    if (chosen == 1U)
    {
        s_ov.fast_forward_toggled = false;
        s_ov.fast_forward_active = false;
        SyncEffectiveAudio();
        SyncEffectiveVsync();
        PushToast("Normal Speed");
        return;
    }
    s_ov.cfg.settings->fast_forward_speed = chosen;
    s_ov.fast_forward_toggled = true;
    s_ov.fast_forward_active = true;
    SaveCurrentSettings();
    PushToast(FormatFastForwardLabel(chosen));
}

void ExecuteRadialSelection(int index)
{
    if (s_ov.radial.speed_ring)
    {
        ApplyRadialSpeedSelection(index);
        return;
    }
    if (index == static_cast<int>(RadialAction::FastForward))
    {
        s_ov.radial.speed_ring = true;
        s_ov.radial.hovered = -1;
        return;
    }
    CloseAllMenus();
    switch (static_cast<RadialAction>(index))
    {
    case RadialAction::Resume:
        break;
    case RadialAction::QuickSave:
        DoSaveSlot(s_ov.active_slot);
        break;
    case RadialAction::QuickLoad:
        DoLoadSlot(s_ov.active_slot);
        break;
    case RadialAction::Rewind:
        OpenRewindBar();
        break;
    case RadialAction::FastForward:
        break;
    case RadialAction::Screenshot:
        DoScreenshot();
        break;
    case RadialAction::VideoSettings:
        OpenMenuOnTab(OverlayTab::Video);
        break;
    case RadialAction::Controls:
        OpenMenuOnTab(OverlayTab::Controls);
        break;
    }
}

void ExecuteSoftReset()
{
    if (s_ov.cfg.machine == nullptr || s_ov.cfg.disc == nullptr)
    {
        return;
    }
    if (s_ov.cfg.machine->SoftReset(*s_ov.cfg.disc))
    {
        s_ov.rewind.Clear();
        s_ov.last_rewind_vsync = 0;
        s_ov.confirm_reset_open = false;
        CloseAllMenus();
        PushToast("Game Soft Reset", theme::kAccent);
    }
    else
    {
        PushToast("Soft Reset failed", theme::kDanger);
    }
}

bool HandleMenuAndHelpHotkeys(std::uint32_t trig)
{
    if (ActionHit(trig, InputAction::Menu))
    {
        if (s_ov.mode == OverlayMode::RewindBar)
        {
            CancelRewindBar();
        }
        else if (s_ov.mode == OverlayMode::MainMenu)
        {
            CloseAllMenus();
        }
        else
        {
            OpenMenuOnTab(OverlayTab::SaveStates);
        }
        return true;
    }
    if (ActionHit(trig, InputAction::Help))
    {
        if (s_ov.mode == OverlayMode::MainMenu && s_ov.tab == OverlayTab::Controls)
        {
            CloseAllMenus();
        }
        else
        {
            OpenMenuOnTab(OverlayTab::Controls);
        }
        return true;
    }
    return false;
}

void HandleSlotAndCaptureHotkeys(std::uint32_t trig)
{
    if (ActionHit(trig, InputAction::Fullscreen) && s_ov.cfg.settings != nullptr)
    {
        s_ov.cfg.settings->fullscreen = !psx::IsFullscreen();
        SaveCurrentSettings();
    }
    if (ActionHit(trig, InputAction::Screenshot))
    {
        DoScreenshot();
    }
    if (ActionHit(trig, InputAction::PrevSlot))
    {
        s_ov.active_slot = (s_ov.active_slot <= 1) ? kSaveStateSlotCount : (s_ov.active_slot - 1);
        PushToast(std::format("Quick Slot {}", s_ov.active_slot));
    }
    if (ActionHit(trig, InputAction::NextSlot))
    {
        s_ov.active_slot = (s_ov.active_slot >= kSaveStateSlotCount) ? 1 : (s_ov.active_slot + 1);
        PushToast(std::format("Quick Slot {}", s_ov.active_slot));
    }
    if (ActionHit(trig, InputAction::QuickSave))
    {
        DoSaveSlot(s_ov.active_slot);
    }
    if (ActionHit(trig, InputAction::QuickLoad))
    {
        DoLoadSlot(s_ov.active_slot);
    }
}

void CycleFastForwardSpeed()
{
    if (s_ov.cfg.settings == nullptr)
    {
        return;
    }
    static constexpr std::array<unsigned, 5> kCycle = {2U, 3U, 4U, 8U, kUncappedFastForwardSpeed};
    std::size_t idx = 0U;
    for (std::size_t i = 0; i < kCycle.size(); ++i)
    {
        if (kCycle[i] == s_ov.cfg.settings->fast_forward_speed)
        {
            idx = (i + 1U) % kCycle.size();
            break;
        }
    }
    s_ov.cfg.settings->fast_forward_speed = kCycle[idx];
    SaveCurrentSettings();
    PushToast(FormatFastForwardLabel(kCycle[idx]));
}

void CycleMetricsHudMode()
{
    if (s_ov.cfg.settings == nullptr)
    {
        return;
    }
    s_ov.cfg.settings->metrics_hud_mode =
        (s_ov.cfg.settings->metrics_hud_mode + 1) % kMetricsHudModeCount;
    s_ov.cfg.settings->show_fps = (s_ov.cfg.settings->metrics_hud_mode > 0);
    SaveCurrentSettings();
    static constexpr std::array<const char*, kMetricsHudModeCount> kNames = {
        "Metrics HUD: Off", "Metrics HUD: Compact", "Metrics HUD: Full Systems"};
    PushToast(kNames[static_cast<std::size_t>(s_ov.cfg.settings->metrics_hud_mode)]);
}

void HandleSessionHotkeys(std::uint32_t trig)
{
    if (ActionHit(trig, InputAction::Rewind))
    {
        if (s_ov.mode == OverlayMode::RewindBar)
        {
            CancelRewindBar();
        }
        else
        {
            OpenRewindBar();
        }
    }
    if (ActionHit(trig, InputAction::Pause))
    {
        if (s_ov.mode == OverlayMode::QuickPause)
        {
            CloseAllMenus();
        }
        else if (s_ov.mode == OverlayMode::Hidden)
        {
            SetMode(OverlayMode::QuickPause);
        }
    }
    if (ActionHit(trig, InputAction::SoftReset))
    {
        OpenMenuOnTab(OverlayTab::System);
        s_ov.confirm_reset_open = true;
    }
    if (ActionHit(trig, InputAction::FastForwardCycle))
    {
        CycleFastForwardSpeed();
    }
    if (ActionHit(trig, InputAction::MetricsHud))
    {
        CycleMetricsHudMode();
    }
}

void HandleHotkeys(const RouterOutput& router)
{
    if (s_ov.rebind.active || HandleMenuAndHelpHotkeys(router.shell_triggers))
    {
        return;
    }
    HandleSlotAndCaptureHotkeys(router.shell_triggers);
    HandleSessionHotkeys(router.shell_triggers);
}

void UpdateFastForward(const RouterOutput& router)
{
    if (s_ov.cfg.settings == nullptr || s_ov.mode != OverlayMode::Hidden)
    {
        return;
    }
    const bool ff_down = ActionHit(router.shell_active, InputAction::FastForward);
    const bool ff_trig = ActionHit(router.shell_triggers, InputAction::FastForward);
    const bool prev_ff = s_ov.fast_forward_active;
    if (s_ov.cfg.settings->fast_forward_toggle)
    {
        if (ff_trig)
        {
            s_ov.fast_forward_toggled = !s_ov.fast_forward_toggled;
        }
        s_ov.fast_forward_active = s_ov.fast_forward_toggled;
    }
    else
    {
        s_ov.fast_forward_active = ff_down;
    }
    if (s_ov.fast_forward_active != prev_ff)
    {
        SyncEffectiveAudio();
        SyncEffectiveVsync();
        if (s_ov.cfg.settings->fast_forward_toggle)
        {
            PushToast(s_ov.fast_forward_active
                          ? FormatFastForwardLabel(s_ov.cfg.settings->fast_forward_speed)
                          : "Normal Speed");
        }
    }
}

void UpdateFastForwardAndRadial(const RouterOutput& router)
{
    UpdateFastForward(router);
    if (router.radial_held && !s_ov.prev_radial_held && s_ov.mode == OverlayMode::Hidden)
    {
        SetMode(OverlayMode::Radial);
    }
    else if (!router.radial_held && s_ov.prev_radial_held && s_ov.mode == OverlayMode::Radial)
    {
        ExecuteRadialSelection(s_ov.radial.hovered);
    }
    s_ov.prev_radial_held = router.radial_held;
}

bool ComputeScrubStep(int dir, float dt_sec)
{
    if (dir == 0)
    {
        s_ov.scrub_dir = 0;
        return false;
    }
    if (dir != s_ov.scrub_dir)
    {
        s_ov.scrub_dir = dir;
        s_ov.scrub_repeat_timer = kScrubRepeatDelaySec;
        return true;
    }
    s_ov.scrub_repeat_timer -= dt_sec;
    if (s_ov.scrub_repeat_timer <= 0.0F)
    {
        s_ov.scrub_repeat_timer = kScrubRepeatStepSec;
        return true;
    }
    return false;
}

void StepRewindCursor(int dir)
{
    const std::size_t max_idx = s_ov.rewind.Size() - 1U;
    if (dir < 0 && s_ov.rewind_cursor > 0U)
    {
        --s_ov.rewind_cursor;
        PreviewRewindCursor();
    }
    else if (dir > 0 && s_ov.rewind_cursor < max_idx)
    {
        ++s_ov.rewind_cursor;
        PreviewRewindCursor();
    }
}

void UpdateRewindScrubInput(float dt_sec)
{
    if (s_ov.mode != OverlayMode::RewindBar || s_ov.rewind.Size() == 0U)
    {
        return;
    }
    const PadDeviceState pad = CurrentGamepadState();
    const bool go_left = ImGui::IsKeyDown(ImGuiKey_LeftArrow) ||
                         pad.buttons[static_cast<std::size_t>(PadToken::DpadLeft)] ||
                         pad.buttons[static_cast<std::size_t>(PadToken::LeftShoulder)];
    const bool go_right = ImGui::IsKeyDown(ImGuiKey_RightArrow) ||
                          pad.buttons[static_cast<std::size_t>(PadToken::DpadRight)] ||
                          pad.buttons[static_cast<std::size_t>(PadToken::RightShoulder)];
    const int dir = (go_right ? 1 : 0) - (go_left ? 1 : 0);
    if (ComputeScrubStep(dir, dt_sec))
    {
        StepRewindCursor(dir);
    }
    if (ImGui::IsKeyPressed(ImGuiKey_Enter) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter) ||
        ImGui::IsKeyPressed(ImGuiKey_GamepadFaceDown))
    {
        ConfirmRewindBar();
    }
    else if (ImGui::IsKeyPressed(ImGuiKey_Escape) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight))
    {
        CancelRewindBar();
    }
}

void DrawSystemView()
{
    DrawSectionHeader(s_ov.fonts, "System & Session",
                      "Fast-forward, rewind history, screenshots, soft reset and exit.");
    if (s_ov.cfg.settings != nullptr &&
        DrawGameplaySettingsCard(s_ov.fonts, *s_ov.cfg.settings, &s_ov.metrics))
    {
        SaveCurrentSettings();
    }
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(kSystemCardPad, kSystemCardPad));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, kSystemCardRounding);
    if (ImGui::BeginChild("##sys_actions", ImVec2(0.0F, 0.0F),
                          ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY))
    {
        PushUiFont(s_ov.fonts.semibold);
        ImGui::TextColored(theme::kAccent, "SESSION ACTIONS");
        PopUiFont(s_ov.fonts.semibold);
        ImGui::Dummy(ImVec2(0.0F, kSectionGap));
        if (DrawSecondaryButton("Take PNG Screenshot (F12)"))
        {
            DoScreenshot();
        }
        ImGui::SameLine();
        if (DrawSecondaryButton("Open Rewind Timeline (F4)"))
        {
            OpenRewindBar();
        }
        ImGui::SameLine();
        if (DrawDangerButton("Soft Reset (Ctrl+R)"))
        {
            s_ov.confirm_reset_open = true;
        }
        ImGui::SameLine();
        if (DrawDangerButton("Exit Game"))
        {
            psx::RequestQuit();
        }
    }
    ImGui::EndChild();
    ImGui::PopStyleVar(2);
}

void DrawResetConfirmModal()
{
    if (!s_ov.confirm_reset_open)
    {
        return;
    }
    ImGui::OpenPopup("Confirm Soft Reset");
    const ImVec2 center = ImGui::GetMainViewport()->GetCenter();
    ImGui::SetNextWindowPos(center, ImGuiCond_Always, ImVec2(kHalf, kHalf));
    ImGui::SetNextWindowSize(ImVec2(kModalWidth, 0.0F), ImGuiCond_Always);
    if (ImGui::BeginPopupModal("Confirm Soft Reset", nullptr,
                               ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove))
    {
        const std::string_view title = (s_ov.cfg.game != nullptr && !s_ov.cfg.game->title.empty())
                                           ? s_ov.cfg.game->title
                                           : std::string_view("the game");
        const std::string msg =
            std::format("Restart {} from the beginning? Any unsaved progress since your last "
                        "memory card save or save state will be lost.",
                        title);
        ImGui::TextWrapped("%s", msg.c_str());
        ImGui::Dummy(ImVec2(0.0F, kModalGap));
        if (DrawDangerButton("Reset Now"))
        {
            ImGui::CloseCurrentPopup();
            ExecuteSoftReset();
        }
        ImGui::SameLine();
        if (DrawSecondaryButton("Cancel"))
        {
            s_ov.confirm_reset_open = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}

void SelectOverlayTab(OverlayTab t)
{
    if (t == OverlayTab::Resume)
    {
        CloseAllMenus();
        return;
    }
    if (s_ov.tab != t)
    {
        s_ov.tab = t;
        s_ov.focus_first_item = true;
    }
    if (t == OverlayTab::SaveStates)
    {
        RefreshSlotSummaries();
    }
}

void DrawRailTabButton(OverlayTab t, float height)
{
    const char* label = kTabNames[static_cast<std::size_t>(t)];
    if (DrawRailItem(label, s_ov.tab == t, height))
    {
        SelectOverlayTab(t);
    }
}

void DrawCompactTopTabs(float scale)
{
    ImGui::PushStyleColor(ImGuiCol_ChildBg, theme::kRail);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,
                        ImVec2(kCompactTopPadX * scale, kCompactTopPadY * scale));
    if (ImGui::BeginChild("##top_tabs", ImVec2(0.0F, kCompactTopBarHeight * scale),
                          ImGuiChildFlags_Borders))
    {
        for (std::size_t i = 0; i < kTabNames.size(); ++i)
        {
            if (i > 0U)
            {
                ImGui::SameLine();
            }
            const auto t = static_cast<OverlayTab>(i);
            const bool active = (s_ov.tab == t);
            const bool hit =
                active ? DrawPrimaryButton(kTabNames[i], ImVec2(0.0F, kCompactTopBtnH * scale))
                       : DrawSecondaryButton(kTabNames[i], ImVec2(0.0F, kCompactTopBtnH * scale));
            if (hit)
            {
                SelectOverlayTab(t);
            }
        }
    }
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
}

void DrawSidebarRail(float scale)
{
    ImGui::PushStyleColor(ImGuiCol_ChildBg, theme::kRail);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(kRailPadX * scale, kRailPadY * scale));
    if (ImGui::BeginChild("##rail", ImVec2(kRailWidth * scale, 0.0F), ImGuiChildFlags_Borders))
    {
        const std::string_view short_name =
            (s_ov.cfg.game != nullptr && !s_ov.cfg.game->short_name.empty())
                ? s_ov.cfg.game->short_name
                : std::string_view("GAME");
        const std::string_view serial = (s_ov.cfg.game != nullptr && !s_ov.cfg.game->serial.empty())
                                            ? s_ov.cfg.game->serial
                                            : std::string_view("PSX");
        PushUiFont(s_ov.fonts.title);
        ImGui::TextColored(theme::kTextPrimary, "%.*s", static_cast<int>(short_name.size()),
                           short_name.data());
        PopUiFont(s_ov.fonts.title);
        ImGui::TextColored(theme::kTextSecondary, "%.*s  •  %ux Scale",
                           static_cast<int>(serial.size()), serial.data(),
                           psx::GetInternalResolution());
        DrawHairlineDivider();
        for (std::size_t i = 0; i < kTabNames.size(); ++i)
        {
            DrawRailTabButton(static_cast<OverlayTab>(i), kNavBtnHeight * scale);
        }
    }
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
}

void DrawSaveStatesTab()
{
    int save_req = 0;
    int load_req = 0;
    int del_req = 0;
    DrawSaveStatesView(s_ov.fonts, s_ov.slots, s_ov.active_slot, save_req, load_req, del_req);
    if (save_req > 0)
    {
        DoSaveSlot(save_req);
    }
    if (load_req > 0)
    {
        DoLoadSlot(load_req);
    }
    if (del_req > 0)
    {
        DoDeleteSlot(del_req);
    }
}

void DrawControlsTab()
{
    bool reset_req = false;
    if (DrawControlsAndHelpView(s_ov.fonts, s_ov.bindings, s_ov.rebind, reset_req))
    {
        SaveCurrentKeybindings();
    }
    if (reset_req)
    {
        s_ov.bindings = DefaultKeybindings();
        s_ov.rebind.Cancel();
        SaveCurrentKeybindings();
        PushToast("Controls reset to defaults", theme::kAccent);
    }
}

void DrawCurrentTabBody()
{
    switch (s_ov.tab)
    {
    case OverlayTab::SaveStates:
        DrawSaveStatesTab();
        break;
    case OverlayTab::Video:
        if (s_ov.cfg.settings != nullptr && DrawVideoSettingsView(s_ov.fonts, *s_ov.cfg.settings))
        {
            SaveCurrentSettings();
        }
        break;
    case OverlayTab::Audio:
        if (s_ov.cfg.settings != nullptr && DrawAudioSettingsView(s_ov.fonts, *s_ov.cfg.settings))
        {
            SaveCurrentSettings();
        }
        break;
    case OverlayTab::Controls:
        DrawControlsTab();
        break;
    case OverlayTab::Performance:
        DrawPerformanceView(s_ov.fonts, s_ov.metrics);
        break;
    case OverlayTab::System:
        DrawSystemView();
        break;
    case OverlayTab::Resume:
    case OverlayTab::Count:
        break;
    }
}

void DrawActiveTabContent(float scale)
{
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,
                        ImVec2(kContentPadX * scale, kContentPadY * scale));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.0F, 0.0F, 0.0F, 0.0F));
    if (ImGui::BeginChild("##content", ImVec2(0.0F, 0.0F), ImGuiChildFlags_None))
    {
        const float avail_w = ImGui::GetContentRegionAvail().x;
        const float col_w = std::min(avail_w, kMaxContentWidth * scale);
        if (avail_w > col_w)
        {
            ImGui::SetCursorPosX(ImGui::GetCursorPosX() + ((avail_w - col_w) * kHalf));
        }
        ImGui::BeginGroup();
        ImGui::PushItemWidth(col_w);
        if (s_ov.focus_first_item)
        {
            ImGui::SetKeyboardFocusHere();
            s_ov.focus_first_item = false;
        }
        DrawCurrentTabBody();
        ImGui::PopItemWidth();
        ImGui::EndGroup();
    }
    ImGui::EndChild();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
}

void DrawMainMenuShell()
{
    if (s_ov.menu_alpha <= kMinVisibleAlpha)
    {
        return;
    }
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    const float scale = ResponsiveUiScale(display);
    DrawBackdropVignette(ImGui::GetBackgroundDrawList(), display, s_ov.menu_alpha, false);

    ImGui::SetNextWindowPos(ImVec2(0.0F, 0.0F), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(display.x, std::max(1.0F, display.y - kFooterBarHeight)),
                             ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, s_ov.menu_alpha);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0F, 0.0F));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.0F, 0.0F, 0.0F, 0.0F));
    constexpr ImGuiWindowFlags kShellFlags =
        ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoBringToFrontOnFocus;
    if (ImGui::Begin("##engine_overlay_shell", nullptr, kShellFlags))
    {
        if (display.x < kCompactLayoutWidth)
        {
            DrawCompactTopTabs(scale);
            DrawActiveTabContent(scale);
        }
        else
        {
            DrawSidebarRail(scale);
            ImGui::SameLine(0.0F, 0.0F);
            DrawActiveTabContent(scale);
        }
        DrawResetConfirmModal();
    }
    ImGui::End();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);

    const std::string footer =
        s_ov.last_input_gamepad
            ? std::format(
                  "{} Navigate  •  {} Confirm  •  {} Back  •  {}/{} Switch Tab  •  {} Resume",
                  glyphs::kDpad, glyphs::kPsCross, glyphs::kPsCircle, glyphs::kPsL1, glyphs::kPsR1,
                  glyphs::kStart)
            : std::string("Arrows / WASD: Navigate  •  Enter: Confirm  •  Q / E: Switch Tab  •  "
                          "Esc: Resume");
    DrawFooterBar(s_ov.fonts, footer);
}

void StepMenuTab(int delta)
{
    if (s_ov.confirm_reset_open)
    {
        return;
    }
    const int tab_count = static_cast<int>(OverlayTab::Count);
    const int cur = static_cast<int>(s_ov.tab);
    const auto target = static_cast<OverlayTab>((cur + delta + tab_count) % tab_count);
    const OverlayTab wrapped = (delta < 0) ? OverlayTab::System : OverlayTab::SaveStates;
    SelectOverlayTab(target == OverlayTab::Resume ? wrapped : target);
}

bool PadRising(const PadDeviceState& pad, PadToken token, bool& prev)
{
    const bool down = pad.buttons[static_cast<std::size_t>(token)];
    const bool hit = down && !prev;
    prev = down;
    return hit;
}

void UpdateMenuGamepadShortcuts()
{
    if (s_ov.mode != OverlayMode::MainMenu || s_ov.rebind.active)
    {
        return;
    }
    const PadDeviceState pad = CurrentGamepadState();
    const bool circle_hit = PadRising(pad, PadToken::East, s_ov.prev_circle_down);
    const bool l1_hit = PadRising(pad, PadToken::LeftShoulder, s_ov.prev_l1_down);
    const bool r1_hit = PadRising(pad, PadToken::RightShoulder, s_ov.prev_r1_down);
    const bool start_hit = PadRising(pad, PadToken::Start, s_ov.prev_start_down);
    if (circle_hit)
    {
        if (s_ov.confirm_reset_open)
        {
            s_ov.confirm_reset_open = false;
        }
        else
        {
            CloseAllMenus();
        }
    }
    if (start_hit && !s_ov.confirm_reset_open)
    {
        CloseAllMenus();
    }
    if (l1_hit || ImGui::IsKeyPressed(ImGuiKey_Q, false))
    {
        StepMenuTab(-1);
    }
    if (r1_hit || ImGui::IsKeyPressed(ImGuiKey_E, false))
    {
        StepMenuTab(1);
    }
}

void RefreshLiveMetrics()
{
    const psx::VideoStats vs = psx::GetVideoStats();
    s_ov.metrics.audio = psx::GetAudioStats();
    s_ov.metrics.internal_res = vs.internal_res;
    s_ov.metrics.gpu_batches = vs.gpu_batches;
    s_ov.metrics.gpu_triangles = vs.gpu_triangles;
    s_ov.metrics.gpu_hazard_flushes = vs.gpu_hazard_flushes;
    s_ov.metrics.driver_vsync = vs.driver_vsync;
    s_ov.metrics.is_pal = psx::IsPalVideoMode();
    s_ov.metrics.fast_cd_load = s_ov.cfg.settings != nullptr && s_ov.cfg.settings->fast_cd_load;
    s_ov.metrics.cd_cache_hit_pct =
        s_ov.cfg.disc != nullptr ? static_cast<float>(s_ov.cfg.disc->CacheStats().HitRatePct())
                                 : 0.0F;
    s_ov.metrics.input_gamepad = s_ov.last_input_gamepad;
    s_ov.metrics.connected_gamepads = ConnectedGamepadCount();
    s_ov.metrics.gamepad_poll_us = LastGamepadPollUs();
    s_ov.metrics.active_overlay.clear();
    if (s_ov.cfg.machine != nullptr)
    {
        const auto installed = s_ov.cfg.machine->Images().Installed();
        if (!installed.empty() && installed.back()->name != nullptr)
        {
            s_ov.metrics.active_overlay = installed.back()->name;
        }
    }
    s_ov.metrics.rewind_used_mb = static_cast<float>(s_ov.rewind.MemoryBytes()) / kBytesPerMb;
    s_ov.metrics.rewind_frames = s_ov.rewind.Size();
    if (s_ov.rewind.Size() > 1U)
    {
        const auto oldest = s_ov.rewind.VSyncAt(0U).value_or(0U);
        const auto newest = s_ov.rewind.VSyncAt(s_ov.rewind.Size() - 1U).value_or(oldest);
        s_ov.metrics.rewind_seconds =
            static_cast<float>(newest >= oldest ? newest - oldest : 0U) / kNtscVBlanksPerSec;
    }
    else
    {
        s_ov.metrics.rewind_seconds = 0.0F;
    }
}

void OnGpuInit(SDL_Window* window, SDL_GPUDevice* device)
{
    if (s_ov.prev_init != nullptr)
    {
        s_ov.prev_init(window, device);
    }
    if (window == nullptr || device == nullptr || s_ov.gpu_ready)
    {
        return;
    }
    s_ov.window = window;
    s_ov.device = device;
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad;
    s_ov.fonts = LoadUiFonts(io);
    const float scale = SDL_GetWindowDisplayScale(window);
    ApplyRpgTheme(scale > 0.0F ? scale : 1.0F);
    ImGui_ImplSDL3_InitForSDLGPU(window);
    ImGui_ImplSDLGPU3_InitInfo info{};
    info.Device = device;
    info.ColorTargetFormat = SDL_GetGPUSwapchainTextureFormat(device, window);
    info.MSAASamples = SDL_GPU_SAMPLECOUNT_1;
    if (ImGui_ImplSDLGPU3_Init(&info))
    {
        s_ov.gpu_ready = true;
        RefreshSlotSummaries();
    }
    if (s_ov.cfg.settings != nullptr)
    {
        ApplyRuntimeSettings(*s_ov.cfg.settings);
        SyncEffectiveAudio();
    }
}

void HandleWindowFocusOrScale(const SDL_Event& event)
{
    if (event.type == SDL_EVENT_WINDOW_FOCUS_LOST)
    {
        s_ov.window_focused = false;
        s_ov.focus_paused = s_ov.cfg.settings != nullptr && s_ov.cfg.settings->pause_on_focus_loss;
        SyncEffectiveAudio();
    }
    else if (event.type == SDL_EVENT_WINDOW_FOCUS_GAINED)
    {
        s_ov.window_focused = true;
        s_ov.focus_paused = false;
        SyncEffectiveAudio();
    }
    else if (event.type == SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED && s_ov.gpu_ready &&
             s_ov.window != nullptr)
    {
        const float scale = SDL_GetWindowDisplayScale(s_ov.window);
        ApplyRpgTheme(scale > 0.0F ? scale : 1.0F);
    }
}

bool IsInteractiveInputEvent(Uint32 type)
{
    return type == SDL_EVENT_KEY_DOWN || type == SDL_EVENT_KEY_UP || type == SDL_EVENT_TEXT_INPUT ||
           type == SDL_EVENT_GAMEPAD_BUTTON_DOWN || type == SDL_EVENT_GAMEPAD_BUTTON_UP ||
           type == SDL_EVENT_GAMEPAD_AXIS_MOTION;
}

void OnSdlEvent(const SDL_Event* event)
{
    if (s_ov.prev_event != nullptr)
    {
        s_ov.prev_event(event);
    }
    if (event == nullptr)
    {
        return;
    }
    HandleWindowFocusOrScale(*event);
    if (event->type == SDL_EVENT_GAMEPAD_BUTTON_DOWN ||
        event->type == SDL_EVENT_GAMEPAD_AXIS_MOTION)
    {
        s_ov.last_input_gamepad = true;
    }
    else if (event->type == SDL_EVENT_KEY_DOWN || event->type == SDL_EVENT_MOUSE_BUTTON_DOWN)
    {
        s_ov.last_input_gamepad = false;
    }
    if (s_ov.rebind.active)
    {
        if (s_ov.rebind.HandleSdlEvent(event, s_ov.bindings))
        {
            SaveCurrentKeybindings();
            PushToast("Binding updated", theme::kAccent);
        }
        return;
    }
    if (s_ov.gpu_ready && (!IsInteractiveInputEvent(event->type) || IsInteractiveMode(s_ov.mode)))
    {
        ImGui_ImplSDL3_ProcessEvent(event);
    }
}

void TickTimersAndToasts(float dt_sec)
{
    const float target_alpha = (s_ov.mode == OverlayMode::MainMenu) ? 1.0F : 0.0F;
    const float step = kFadeSpeedPerSec * dt_sec;
    if (s_ov.menu_alpha < target_alpha)
    {
        s_ov.menu_alpha = std::min(target_alpha, s_ov.menu_alpha + step);
    }
    else if (s_ov.menu_alpha > target_alpha)
    {
        s_ov.menu_alpha = std::max(target_alpha, s_ov.menu_alpha - step);
    }
    for (OsdToast& toast : s_ov.toasts)
    {
        toast.remaining_sec -= dt_sec;
    }
    std::erase_if(s_ov.toasts, [](const OsdToast& t) { return t.remaining_sec <= 0.0F; });
}

void DrawRewindMode(float dt_sec)
{
    UpdateRewindScrubInput(dt_sec);
    const std::size_t n = s_ov.rewind.Size();
    const auto cur_vsync = s_ov.rewind.VSyncAt(s_ov.rewind_cursor).value_or(0U);
    const auto newest_vsync = n > 0U ? s_ov.rewind.VSyncAt(n - 1U).value_or(cur_vsync) : 0U;
    RewindBarViewData bar{
        .frame_count = n,
        .cursor = s_ov.rewind_cursor,
        .buffered_seconds = s_ov.metrics.rewind_seconds,
        .offset_seconds =
            static_cast<float>(newest_vsync >= cur_vsync ? newest_vsync - cur_vsync : 0U) /
            kNtscVBlanksPerSec,
    };
    DrawRewindTimelineBar(s_ov.fonts, bar);
    if (bar.changed)
    {
        s_ov.rewind_cursor = bar.cursor;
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
}

void DrawRadialMode()
{
    const PadDeviceState pad = CurrentGamepadState();
    const bool use_right = ((pad.right_x * pad.right_x) + (pad.right_y * pad.right_y)) >
                           ((pad.left_x * pad.left_x) + (pad.left_y * pad.left_y));
    const float sx = use_right ? pad.right_x : pad.left_x;
    const float sy = use_right ? pad.right_y : pad.left_y;
    bool clicked = false;
    DrawRadialQuickMenu(s_ov.fonts, s_ov.radial, sx, sy, clicked);
    if (clicked)
    {
        ExecuteRadialSelection(s_ov.radial.hovered);
    }
}

void DrawActiveOverlayLayers(float dt)
{
    DrawMainMenuShell();
    UpdateMenuGamepadShortcuts();

    if (s_ov.mode == OverlayMode::RewindBar)
    {
        DrawRewindMode(dt);
    }
    else if (s_ov.mode == OverlayMode::Radial)
    {
        DrawRadialMode();
    }
    else if (s_ov.mode == OverlayMode::QuickPause)
    {
        DrawPausedPill(s_ov.fonts);
    }
    const int hud_mode = s_ov.cfg.settings != nullptr ? s_ov.cfg.settings->metrics_hud_mode : 0;
    if (s_ov.cfg.settings != nullptr && (hud_mode > 0 || s_ov.fast_forward_active) &&
        s_ov.mode != OverlayMode::MainMenu)
    {
        DrawPerfHudPill(s_ov.fonts, s_ov.metrics, hud_mode, s_ov.fast_forward_active,
                        s_ov.cfg.settings->fast_forward_speed);
    }
    DrawOsdToasts(s_ov.fonts, s_ov.toasts);
}

void OnOverlayFrame()
{
    if (s_ov.prev_frame != nullptr)
    {
        s_ov.prev_frame();
    }
    if (!s_ov.gpu_ready)
    {
        return;
    }
    const std::uint64_t now_ns = SDL_GetTicksNS();
    const float dt = s_ov.last_tick_ns == 0U
                         ? kDefaultFrameDtSec
                         : std::clamp(static_cast<float>(now_ns - s_ov.last_tick_ns) * kNsToSec,
                                      0.0F, kMaxFrameDtSec);
    s_ov.last_tick_ns = now_ns;
    TickTimersAndToasts(dt);
    RefreshLiveMetrics();

    if (s_ov.rebind.active && s_ov.rebind.PollGamepadCapture(CurrentGamepadState(), s_ov.bindings))
    {
        SaveCurrentKeybindings();
        PushToast("Gamepad binding updated", theme::kAccent);
    }

    ImGui_ImplSDLGPU3_NewFrame();
    ImGui_ImplSDL3_NewFrame();
    ImGui::NewFrame();
    DrawActiveOverlayLayers(dt);
    ImGui::Render();
}

void OnGpuPrepare(SDL_GPUCommandBuffer* cmd)
{
    if (s_ov.prev_prepare != nullptr)
    {
        s_ov.prev_prepare(cmd);
    }
    if (!s_ov.gpu_ready)
    {
        return;
    }
    UploadDirtyThumbnails(cmd);
    if (ImDrawData* dd = ImGui::GetDrawData())
    {
        ImGui_ImplSDLGPU3_PrepareDrawData(dd, cmd);
    }
}

void OnGpuRender(SDL_GPUCommandBuffer* cmd, SDL_GPURenderPass* pass)
{
    if (s_ov.prev_render != nullptr)
    {
        s_ov.prev_render(cmd, pass);
    }
    if (!s_ov.gpu_ready)
    {
        return;
    }
    if (ImDrawData* dd = ImGui::GetDrawData())
    {
        ImGui_ImplSDLGPU3_RenderDrawData(dd, cmd, pass);
    }
}

void OnGpuDestroy()
{
    if (s_ov.gpu_ready)
    {
        ReleaseSlotTextures();
        ImGui_ImplSDLGPU3_Shutdown();
        ImGui_ImplSDL3_Shutdown();
        ImGui::DestroyContext();
        s_ov.gpu_ready = false;
    }
    s_ov.window = nullptr;
    s_ov.device = nullptr;
    if (s_ov.prev_destroy != nullptr)
    {
        s_ov.prev_destroy();
    }
}

void MaybeCaptureRewindSnapshot()
{
    if (s_ov.cfg.machine == nullptr || s_ov.cfg.settings == nullptr ||
        !s_ov.cfg.settings->rewind_enabled || s_ov.mode != OverlayMode::Hidden)
    {
        return;
    }
    const std::uint64_t vsync = s_ov.cfg.machine->VSync();
    if (vsync < s_ov.last_rewind_vsync + kRewindCaptureIntervalVBlanks ||
        !s_ov.cfg.machine->CanSnapshot())
    {
        return;
    }
    if (s_ov.cfg.machine->CaptureSnapshotBytes(s_ov.rewind_scratch) == psx::SnapshotError::Ok)
    {
        (void)s_ov.rewind.Push(vsync, s_ov.rewind_scratch);
        s_ov.last_rewind_vsync = vsync;
    }
}

}

void InstallOverlay(const OverlayConfig& config)
{
    CloseOverlay();
    s_ov.cfg = config;
    s_ov.installed = true;
    s_ov.mode = OverlayMode::Hidden;
    s_ov.tab = OverlayTab::SaveStates;
    s_ov.active_slot = 1;
    s_ov.menu_alpha = 0.0F;
    s_ov.fast_forward_toggled = false;
    s_ov.fast_forward_active = false;
    s_ov.bindings = CurrentKeybindings();
    const unsigned mb =
        config.settings != nullptr ? config.settings->rewind_buffer_mb : kDefaultRewindBufferMb;
    s_ov.rewind = psx::RewindBuffer(
        psx::RewindConfig{.max_memory_bytes = static_cast<std::size_t>(mb) * kMbBytes});
    s_ov.metrics.rewind_budget_mb = static_cast<float>(mb);

    s_ov.prev_init = psx::SetOverlayGpuInitCallback(OnGpuInit);
    s_ov.prev_prepare = psx::SetOverlayGpuPrepareCallback(OnGpuPrepare);
    s_ov.prev_render = psx::SetOverlayGpuRenderCallback(OnGpuRender);
    s_ov.prev_frame = psx::SetOverlayFrameCallback(OnOverlayFrame);
    s_ov.prev_event = psx::SetOverlaySdlEventCallback(OnSdlEvent);
    s_ov.prev_destroy = psx::SetOverlayDestroyCallback(OnGpuDestroy);
    if (config.settings != nullptr)
    {
        ApplyRuntimeSettings(*config.settings);
        SyncEffectiveAudio();
    }
}

void CloseOverlay()
{
    if (!s_ov.installed)
    {
        return;
    }
    if (s_ov.gpu_ready)
    {
        ReleaseSlotTextures();
        ImGui_ImplSDLGPU3_Shutdown();
        ImGui_ImplSDL3_Shutdown();
        ImGui::DestroyContext();
        s_ov.gpu_ready = false;
    }
    s_ov.installed = false;
}

bool OverlayIsPaused()
{
    return s_ov.installed && (s_ov.mode != OverlayMode::Hidden || s_ov.focus_paused);
}

unsigned OverlayFastForwardSteps()
{
    if (!s_ov.installed || !s_ov.fast_forward_active || s_ov.cfg.settings == nullptr ||
        OverlayIsPaused())
    {
        return 1U;
    }
    if (s_ov.cfg.settings->fast_forward_speed == kUncappedFastForwardSpeed)
    {
        return kUncappedFastForwardSubsteps;
    }
    return std::clamp(s_ov.cfg.settings->fast_forward_speed, kMinFastForwardSpeed,
                      kMaxFastForwardSpeed);
}

bool OverlayIsUncappedFastForward()
{
    return s_ov.installed && s_ov.fast_forward_active && s_ov.cfg.settings != nullptr &&
           !OverlayIsPaused() && s_ov.cfg.settings->fast_forward_speed == kUncappedFastForwardSpeed;
}

void StepOverlayPaused()
{
    if (!s_ov.installed)
    {
        return;
    }
    psx::PresentPausedFrame();
    PollWindowState();
    const RouterOutput router = PollInputRouter();
    HandleHotkeys(router);
    UpdateFastForwardAndRadial(router);
}

void OverlayAfterVBlank(const RouterOutput& router, bool presented, float frame_ms, float sim_ms,
                        float gpu_ms, float present_ms, float sim_rate)
{
    if (!s_ov.installed)
    {
        return;
    }
    HandleHotkeys(router);
    UpdateFastForwardAndRadial(router);
    if (presented)
    {
        s_ov.metrics.PushFrame(frame_ms, sim_ms, gpu_ms, present_ms, sim_rate);
        MaybeCaptureRewindSnapshot();
    }
}

void ApplyRuntimeSettings(const Settings& settings)
{
    psx::SetInternalResolution(settings.internal_res);
    psx::SetFullscreen(settings.fullscreen);
    psx::SetAspectMode(settings.aspect_mode);
    psx::SetPresentLinearFilter(settings.linear_filter);
    psx::SetDitherMode(settings.dither_mode);
    psx::SetVsyncMode(settings.vsync_mode);
    psx::SetDebugShowVram(settings.debug_vram);
    psx::SetAudioVolume(settings.volume);
    psx::SetAudioMuted(settings.muted);
    psx::SetFastCdLoad(settings.fast_cd_load);
}

}
