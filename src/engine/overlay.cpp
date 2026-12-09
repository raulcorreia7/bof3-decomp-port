#include "engine/overlay.h"

#include "psx/audio.h"
#include "psx/cd.h"
#include "psx/disc_source.h"
#include "psx/host_platform.h"
#include "psx/snapshot.h"
#include "psx/video.h"

#include "core/fs.h"
#include "core/log.h"
#include "core/raii.h"
#include "core/sys_stats.h"
#include "engine/cheats.h"
#include "engine/disk_worker.h"
#include "engine/game.h"
#include "engine/input_state.h"
#include "engine/keybindings.h"
#include "engine/metrics.h"
#include "engine/options.h"
#include "engine/overlay_views.h"
#include "engine/save_states.h"
#include "engine/ui_fonts.h"
#include "engine/ui_nav.h"
#include "engine/ui_theme.h"
#include "machine.h"
#include <SDL3/SDL_clipboard.h>
#include <SDL3/SDL_dialog.h>
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_gpu.h>
#include <SDL3/SDL_keycode.h>
#include <SDL3/SDL_messagebox.h>
#include <SDL3/SDL_misc.h>
#include <SDL3/SDL_pixels.h>
#include <SDL3/SDL_scancode.h>
#include <SDL3/SDL_stdinc.h>
#include <SDL3/SDL_surface.h>
#include <SDL3/SDL_timer.h>
#include <SDL3/SDL_video.h>
#include <imgui.h>
#include <imgui_impl_sdl3.h>
#include <imgui_impl_sdlgpu3.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <format>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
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
constexpr int kMetricsHudModeCount = 5;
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
constexpr std::uint64_t kSettingsDebounceNs = 300000000ULL;
constexpr std::uint64_t kMetricsRefreshNs = 250000000ULL;
constexpr float kIntroHoldSec = 0.25F;
constexpr float kIntroFadeSec = 0.40F;

struct SdlSurfaceDeleter
{
    void operator()(SDL_Surface* surf) const noexcept
    {
        if (surf != nullptr)
        {
            SDL_DestroySurface(surf);
        }
    }
};

using UniqueSurface = core::UniqueHandle<SDL_Surface, SdlSurfaceDeleter>;
using GpuTextureHandle = core::BoundHandle<SDL_GPUDevice, SDL_GPUTexture, SDL_ReleaseGPUTexture>;
using GpuTransferBufferHandle =
    core::BoundHandle<SDL_GPUDevice, SDL_GPUTransferBuffer, SDL_ReleaseGPUTransferBuffer>;

enum class OverlayTab : std::uint8_t
{
    Resume = 0,
    Saves = 1,
    Video = 2,
    Audio = 3,
    Gameplay = 4,
    Cheats = 5,
    ControlsSystem = 6,
    Count = 7,
};

enum class RadialAction : std::uint8_t
{
    QuickSave = 0,
    QuickLoad = 1,
    Rewind = 2,
    FastForward = 3,
    Cheats = 4,
    Screenshot = 5,
    Video = 6,
    Menu = 7,
};

constexpr std::array<const char*, static_cast<std::size_t>(OverlayTab::Count)> kTabNames = {
    "Resume Game", "Saves", "Video", "Audio", "Gameplay", "Cheats", "Controls & System",
};

enum class OverlayMode : std::uint8_t
{
    Hidden,
    MainMenu,
    RewindBar,
    Radial,
    QuickPause,
};

struct BootPromptState
{
    std::string title;
    std::string subtitle;
    std::string message;
    std::string log_path;
    std::mutex dialog_mutex;
    std::filesystem::path pending_path;
    const DiscCheck* check = nullptr;
    bool accepted = false;
    bool dismissed = false;
};

}

struct OverlayState
{
    OverlayConfig cfg;
    BootPhase boot_phase = BootPhase::Running;
    BootPromptState boot;
    bool installed = false;
    bool gpu_ready = false;
    SDL_Window* window = nullptr;
    SDL_GPUDevice* device = nullptr;
    UiFonts fonts{};

    psx::OverlayGpuInitFn prev_init = nullptr;
    psx::OverlayGpuPrepareFn prev_prepare = nullptr;
    psx::OverlayGpuRenderFn prev_render = nullptr;
    psx::OverlayFrameFn prev_frame = nullptr;
    psx::OverlayDestroyFn prev_destroy = nullptr;

    OverlayMode mode = OverlayMode::Hidden;
    OverlayTab tab = OverlayTab::Saves;
    float menu_alpha = 0.0F;
    float intro_fade_elapsed_sec = 0.0F;
    bool intro_fade_active = false;
    bool window_focused = true;
    bool focus_paused = false;
    bool fast_forward_toggled = false;
    bool fast_forward_active = false;
    bool confirm_reset_open = false;

    int active_slot = 1;
    std::array<SaveSlotCard, kSaveStateSlotCount> slots{};
    std::array<GpuTextureHandle, kSaveStateSlotCount> slot_textures{};
    std::array<bool, kSaveStateSlotCount> slot_dirty{};
    bool settings_save_dirty = false;
    std::uint64_t settings_save_deadline_ns = 0U;
    std::uint64_t last_metrics_refresh_ns = 0U;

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
    bool pending_screenshot = false;
    float applied_ui_scale = 0.0F;
    std::uint16_t last_game_pad = 0;
};

namespace
{
OverlayState* s_active_ov = nullptr;

OverlayState& Ov()
{
    return *s_active_ov;
}

bool OverlayIsPaused()
{
    return s_active_ov != nullptr && s_active_ov->installed &&
           (s_active_ov->mode != OverlayMode::Hidden || s_active_ov->focus_paused);
}

bool IsInteractiveMode(OverlayMode mode)
{
    return mode == OverlayMode::MainMenu || mode == OverlayMode::RewindBar ||
           mode == OverlayMode::Radial;
}

bool ActionHit(std::uint32_t mask, InputAction action)
{
    return (mask & (1U << static_cast<std::size_t>(action))) != 0U;
}

const std::filesystem::path& OverlayDataDir()
{
    return !Ov().cfg.data_dir.empty() ? Ov().cfg.data_dir : Ov().cfg.save_dir;
}

void PushToast(std::string text, ImVec4 accent = theme::kAccent)
{
    Ov().toasts.push_back(OsdToast{
        .text = std::move(text),
        .accent = accent,
        .remaining_sec = kToastDurationSec,
        .total_sec = kToastDurationSec,
    });
    if (Ov().toasts.size() > kMaxToasts)
    {
        Ov().toasts.erase(Ov().toasts.begin());
    }
}

void SyncEffectiveAudio()
{
    if (Ov().cfg.settings == nullptr)
    {
        return;
    }
    const Settings& st = *Ov().cfg.settings;
    const bool ff_mute = Ov().fast_forward_active && st.mute_fast_forward;
    const bool focus_mute = !Ov().window_focused && st.mute_on_focus_loss;
    psx::SetAudioVolume(st.volume);
    psx::SetAudioMuted(st.muted || ff_mute || focus_mute);
    psx::SetAudioPaused(OverlayIsPaused());
}

void SyncEffectiveVsync()
{
    if (Ov().cfg.settings == nullptr)
    {
        return;
    }
    const bool uncapped_ff = Ov().fast_forward_active &&
                             Ov().cfg.settings->fast_forward_speed == kUncappedFastForwardSpeed;
    psx::SetVsyncMode(uncapped_ff ? psx::kVsyncLimitless : Ov().cfg.settings->vsync_mode);
}

void SyncEffectiveFastCdLoad()
{
    if (Ov().cfg.settings == nullptr)
    {
        return;
    }
    psx::SetFastCdLoad(Ov().cfg.force_fast_cd_load || Ov().cfg.settings->fast_cd_load);
}

void ApplyOverlayRuntimeSettings()
{
    if (Ov().cfg.settings == nullptr)
    {
        return;
    }
    ApplyRuntimeSettings(*Ov().cfg.settings);
    SyncEffectiveAudio();
    SyncEffectiveFastCdLoad();
}

void FlushPendingSettingsSave(bool force, std::uint64_t now_ns)
{
    if (!Ov().settings_save_dirty || Ov().cfg.settings == nullptr)
    {
        return;
    }
    if (!force && now_ns < Ov().settings_save_deadline_ns)
    {
        return;
    }
    Ov().settings_save_dirty = false;
    (void)SaveSettings(Ov().cfg.settings_file, *Ov().cfg.settings);
}

void SaveCurrentSettings()
{
    if (Ov().cfg.settings == nullptr)
    {
        return;
    }
    ApplyOverlayRuntimeSettings();
    SyncEffectiveVsync();
    const std::size_t want_bytes =
        static_cast<std::size_t>(Ov().cfg.settings->rewind_buffer_mb) * kMbBytes;
    if (!Ov().cfg.settings->rewind_enabled)
    {
        Ov().rewind.Clear();
    }
    else if (Ov().metrics.rewind_budget_mb !=
             static_cast<float>(Ov().cfg.settings->rewind_buffer_mb))
    {
        Ov().rewind = psx::RewindBuffer(psx::RewindConfig{.max_memory_bytes = want_bytes});
        Ov().metrics.rewind_budget_mb = static_cast<float>(Ov().cfg.settings->rewind_buffer_mb);
    }
    Ov().settings_save_dirty = true;
    Ov().settings_save_deadline_ns = SDL_GetTicksNS() + kSettingsDebounceNs;
}

PadDeviceState ActivePadState()
{
    return Ov().cfg.input != nullptr ? Ov().cfg.input->GamepadState() : PadDeviceState{};
}

void SaveCurrentKeybindings()
{
    if (Ov().cfg.input != nullptr)
    {
        Ov().cfg.input->ApplyBindings(Ov().bindings);
    }
    (void)SaveKeybindingsFile(Ov().cfg.settings_file, Ov().bindings);
}

void ReleaseSlotTextures()
{
    for (std::size_t i = 0; i < Ov().slots.size(); ++i)
    {
        Ov().slot_textures[i].Reset();
        Ov().slots[i].texture = nullptr;
    }
}

void RefreshSlotSummaries()
{
    for (int i = 0; i < kSaveStateSlotCount; ++i)
    {
        const int slot = i + 1;
        const auto idx = static_cast<std::size_t>(i);
        Ov().slots[idx].summary = InspectSaveSlotFile(SaveStatePath(OverlayDataDir(), slot), slot);
        Ov().slot_dirty[idx] = true;
    }
}

void UploadSingleThumbnail(SDL_GPUCommandBuffer* cmd, std::size_t idx)
{
    SaveSlotCard& card = Ov().slots[idx];
    Ov().slot_textures[idx].Reset();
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
    Ov().slot_textures[idx].Reset(Ov().device, SDL_CreateGPUTexture(Ov().device, &tex_info));
    card.texture = Ov().slot_textures[idx].Get();
    if (card.texture == nullptr)
    {
        return;
    }
    const SDL_GPUTransferBufferCreateInfo tb_info{SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD,
                                                  static_cast<Uint32>(pixels * kRgbaBpp), 0};
    const GpuTransferBufferHandle tb(Ov().device,
                                     SDL_CreateGPUTransferBuffer(Ov().device, &tb_info));
    if (!tb)
    {
        return;
    }
    if (auto* mapped =
            static_cast<std::uint8_t*>(SDL_MapGPUTransferBuffer(Ov().device, tb.Get(), false)))
    {
        for (std::size_t p = 0; p < pixels; ++p)
        {
            mapped[(p * kRgbaBpp) + 0U] = sum.thumb_rgb[(p * kRgbBpp) + 0U];
            mapped[(p * kRgbaBpp) + 1U] = sum.thumb_rgb[(p * kRgbBpp) + 1U];
            mapped[(p * kRgbaBpp) + 2U] = sum.thumb_rgb[(p * kRgbBpp) + 2U];
            mapped[(p * kRgbaBpp) + kAlphaChannel] = kOpaqueAlpha;
        }
        SDL_UnmapGPUTransferBuffer(Ov().device, tb.Get());
        SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
        const SDL_GPUTextureTransferInfo src{tb.Get(), 0, sum.thumb_w, sum.thumb_h};
        const SDL_GPUTextureRegion dst{card.texture, 0, 0, 0, 0, 0, sum.thumb_w, sum.thumb_h, 1};
        SDL_UploadToGPUTexture(copy, &src, &dst, false);
        SDL_EndGPUCopyPass(copy);
    }
}

void UploadDirtyThumbnails(SDL_GPUCommandBuffer* cmd)
{
    if (Ov().device == nullptr || cmd == nullptr)
    {
        return;
    }
    for (std::size_t i = 0; i < Ov().slots.size(); ++i)
    {
        if (Ov().slot_dirty[i])
        {
            Ov().slot_dirty[i] = false;
            UploadSingleThumbnail(cmd, i);
        }
    }
}

void SetMode(OverlayMode next)
{
    Ov().mode = next;
    Ov().radial.open = (next == OverlayMode::Radial);
    if (next != OverlayMode::Radial)
    {
        Ov().radial.speed_ring = false;
    }
    if (next == OverlayMode::MainMenu)
    {
        Ov().focus_first_item = true;
    }
    if (next != OverlayMode::MainMenu)
    {
        Ov().rebind.Cancel();
        Ov().confirm_reset_open = false;
    }
    if (Ov().cfg.input != nullptr)
    {
        Ov().cfg.input->SetLayer(IsInteractiveMode(next) ? InputLayer::Overlay : InputLayer::Game);
    }
    SyncEffectiveAudio();
}

void OpenMenuOnTab(OverlayTab tab)
{
    Ov().tab = tab;
    if (Ov().cfg.input != nullptr)
    {
        Ov().bindings = Ov().cfg.input->CurrentBindings();
    }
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
    const core::UniqueMalloc<unsigned char> raw(psx::AllocCapturedFrame(cap_w, cap_h));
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
    psx::SnapshotArchive archive;
    if (const psx::SnapshotError err = Ov().cfg.machine->CaptureSnapshot(archive, &meta);
        err != psx::SnapshotError::Ok)
    {
        return err;
    }
    return archive.Serialize(out);
}

void DoSaveSlot(int slot)
{
    if (Ov().cfg.machine == nullptr || slot < 1 || slot > kSaveStateSlotCount)
    {
        return;
    }
    if (!Ov().cfg.machine->CanSnapshot())
    {
        PushToast("Cannot save right now (mid-transfer or loading)", theme::kAccent);
        return;
    }
    std::vector<std::uint8_t> thumb = CaptureSaveThumbnail();
    const auto now_sec = std::chrono::duration_cast<std::chrono::seconds>(
                             std::chrono::system_clock::now().time_since_epoch())
                             .count();
    SnapshotSlotMeta meta{
        .frame = static_cast<std::uint32_t>(Ov().cfg.machine->FrameCount()),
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
    if (!SharedDiskWorker().EnqueueAtomicWrite(path, std::move(serialized)))
    {
        PushToast(std::format("Save Slot {} failed: disk queue full", slot), theme::kDanger);
        return;
    }
    const auto idx = static_cast<std::size_t>(slot - 1);
    Ov().slots[idx].summary = SaveSlotSummary{.slot = slot,
                                              .occupied = true,
                                              .corrupted = false,
                                              .frame = meta.frame,
                                              .timestamp_sec = meta.timestamp_sec,
                                              .thumb_w = meta.thumb_w,
                                              .thumb_h = meta.thumb_h,
                                              .thumb_rgb = std::move(thumb)};
    Ov().slot_dirty[idx] = true;
    PushToast(std::format("Saved State — Slot {}", slot), theme::kAccent);
}

void DoLoadSlot(int slot)
{
    if (Ov().cfg.machine == nullptr || slot < 1 || slot > kSaveStateSlotCount)
    {
        return;
    }
    if (!Ov().cfg.machine->CanSnapshot())
    {
        PushToast("Cannot load right now (mid-transfer or loading)", theme::kAccent);
        return;
    }
    psx::SnapshotArchive archive;
    std::string err;
    const auto path = SaveStatePath(OverlayDataDir(), slot);
    if (ReadSaveSlotArchive(path, archive, err) != psx::SnapshotError::Ok)
    {
        PushToast(std::format("Slot {} unreadable: {}", slot, err), theme::kDanger);
        return;
    }
    if (const psx::SnapshotError rerr = Ov().cfg.machine->RestoreSnapshot(archive);
        rerr != psx::SnapshotError::Ok)
    {
        PushToast(std::format("Load Slot {} failed: {}", slot, SnapshotErrorString(rerr)),
                  theme::kDanger);
        return;
    }
    Ov().rewind.Clear();
    Ov().last_rewind_vsync = Ov().cfg.machine->VSync();
    CloseAllMenus();
    PushToast(std::format("Loaded State — Slot {}", slot), theme::kAccent);
}

void DoDeleteSlot(int slot)
{
    if (slot < 1 || slot > kSaveStateSlotCount)
    {
        return;
    }
    const auto path = SaveStatePath(OverlayDataDir(), slot);
    if (DeleteSaveSlotFile(path))
    {
        const auto idx = static_cast<std::size_t>(slot - 1);
        Ov().slots[idx].summary = SaveSlotSummary{.slot = slot};
        Ov().slot_dirty[idx] = true;
        PushToast(std::format("Deleted Slot {}", slot), theme::kAccent);
    }
}

void WriteScreenshotPng(const std::filesystem::path& path, int width, int height,
                        std::vector<std::uint8_t> pixels)
{
    const bool dir_ok = core::EnsureParentDir(path);
    const UniqueSurface surf(dir_ok ? SDL_CreateSurfaceFrom(width, height, SDL_PIXELFORMAT_RGB24,
                                                            pixels.data(),
                                                            width * static_cast<int>(kRgbBpp))
                                    : nullptr);
    const bool ok = surf && SDL_SavePNG(surf.get(), path.string().c_str());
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
    if (OverlayDataDir().empty())
    {
        PushToast("Screenshot unavailable in memory-only mode", theme::kAccent);
        return;
    }
    int width = 0;
    int height = 0;
    const core::UniqueMalloc<unsigned char> rgb(psx::AllocCapturedCompositeFrame(width, height));
    if (!rgb)
    {
        PushToast("Screenshot capture failed", theme::kDanger);
        return;
    }
    const std::size_t byte_count =
        static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * kRgbBpp;
    std::vector<std::uint8_t> pixels(rgb.get(), rgb.get() + byte_count);
    const std::time_t now = std::time(nullptr);
    std::tm tm_val{};
#ifdef _WIN32
    (void)localtime_s(&tm_val, &now);
#else
    (void)localtime_r(&now, &tm_val);
#endif
    const std::string_view prefix =
        (Ov().cfg.game != nullptr && !Ov().cfg.game->config_name.empty())
            ? Ov().cfg.game->config_name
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

void PreviewRewindCursor()
{
    if (Ov().cfg.machine == nullptr || Ov().rewind.Size() == 0U)
    {
        return;
    }
    std::uint64_t vsync = 0;
    std::vector<std::uint8_t> bytes;
    if (!Ov().rewind.PeekAt(Ov().rewind_cursor, vsync, bytes))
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
    if (Ov().cfg.settings == nullptr || !Ov().cfg.settings->rewind_enabled)
    {
        PushToast("Rewind is disabled in System settings", theme::kAccent);
        return;
    }
    if (Ov().cfg.machine == nullptr || Ov().rewind.Size() == 0U)
    {
        PushToast("Rewind buffer is empty", theme::kAccent);
        return;
    }
    Ov().rewind_has_cancel =
        (Ov().cfg.machine->CaptureSnapshot(Ov().rewind_cancel_snap) == psx::SnapshotError::Ok);
    Ov().rewind_cursor = Ov().rewind.Size() - 1U;
    Ov().scrub_dir = 0;
    Ov().scrub_repeat_timer = 0.0F;
    SetMode(OverlayMode::RewindBar);
    PreviewRewindCursor();
}

void CancelRewindBar()
{
    if (Ov().cfg.machine != nullptr && Ov().rewind_has_cancel)
    {
        (void)Machine::PreviewSnapshotVisuals(Ov().rewind_cancel_snap);
    }
    Ov().rewind_has_cancel = false;
    CloseAllMenus();
}

void ConfirmRewindBar()
{
    if (Ov().cfg.machine == nullptr || Ov().rewind.Size() == 0U)
    {
        CancelRewindBar();
        return;
    }
    std::uint64_t vsync = 0;
    std::vector<std::uint8_t> bytes;
    psx::SnapshotArchive archive;
    if (!Ov().rewind.PeekAt(Ov().rewind_cursor, vsync, bytes) ||
        psx::SnapshotArchive::Parse(bytes, archive) != psx::SnapshotError::Ok ||
        Ov().cfg.machine->RestoreSnapshot(archive) != psx::SnapshotError::Ok)
    {
        PushToast("Failed to restore rewind snapshot", theme::kDanger);
        CancelRewindBar();
        return;
    }
    const auto newest_vsync = Ov().rewind.VSyncAt(Ov().rewind.Size() - 1U).value_or(vsync);
    const float rewound_sec =
        static_cast<float>(newest_vsync >= vsync ? newest_vsync - vsync : 0U) / kNtscVBlanksPerSec;
    Ov().rewind.TruncateTo(Ov().rewind_cursor + 1U);
    Ov().last_rewind_vsync = vsync;
    Ov().rewind_has_cancel = false;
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
    if (Ov().cfg.settings == nullptr || index < 0 || std::cmp_greater_equal(index, kSpeeds.size()))
    {
        CloseAllMenus();
        return;
    }
    const unsigned chosen = kSpeeds[static_cast<std::size_t>(index)];
    CloseAllMenus();
    if (chosen == 1U)
    {
        Ov().fast_forward_toggled = false;
        Ov().fast_forward_active = false;
        SyncEffectiveAudio();
        SyncEffectiveVsync();
        PushToast("Normal Speed");
        return;
    }
    Ov().cfg.settings->fast_forward_speed = chosen;
    Ov().fast_forward_toggled = true;
    Ov().fast_forward_active = true;
    SaveCurrentSettings();
    PushToast(FormatFastForwardLabel(chosen));
}

void ExecuteRadialSelection(int index)
{
    if (Ov().radial.speed_ring)
    {
        ApplyRadialSpeedSelection(index);
        return;
    }
    if (index == static_cast<int>(RadialAction::FastForward))
    {
        Ov().radial.speed_ring = true;
        Ov().radial.hovered = -1;
        return;
    }
    CloseAllMenus();
    switch (static_cast<RadialAction>(index))
    {
    case RadialAction::QuickSave:
        DoSaveSlot(Ov().active_slot);
        break;
    case RadialAction::QuickLoad:
        DoLoadSlot(Ov().active_slot);
        break;
    case RadialAction::Rewind:
        OpenRewindBar();
        break;
    case RadialAction::FastForward:
        break;
    case RadialAction::Cheats:
        OpenMenuOnTab(OverlayTab::Cheats);
        break;
    case RadialAction::Screenshot:
        Ov().pending_screenshot = true;
        break;
    case RadialAction::Video:
        OpenMenuOnTab(OverlayTab::Video);
        break;
    case RadialAction::Menu:
        OpenMenuOnTab(OverlayTab::Saves);
        break;
    }
}

void ExecuteSoftReset()
{
    if (Ov().cfg.machine == nullptr || Ov().cfg.disc == nullptr)
    {
        return;
    }
    if (Ov().cfg.machine->SoftReset(*Ov().cfg.disc))
    {
        Ov().rewind.Clear();
        Ov().last_rewind_vsync = 0;
        Ov().confirm_reset_open = false;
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
        if (Ov().mode == OverlayMode::RewindBar)
        {
            CancelRewindBar();
        }
        else if (Ov().mode == OverlayMode::MainMenu)
        {
            CloseAllMenus();
        }
        else
        {
            OpenMenuOnTab(OverlayTab::Saves);
        }
        return true;
    }
    if (ActionHit(trig, InputAction::Help))
    {
        if (Ov().mode == OverlayMode::MainMenu && Ov().tab == OverlayTab::ControlsSystem)
        {
            CloseAllMenus();
        }
        else
        {
            OpenMenuOnTab(OverlayTab::ControlsSystem);
        }
        return true;
    }
    return false;
}

void HandleSlotAndCaptureHotkeys(std::uint32_t trig)
{
    if (ActionHit(trig, InputAction::Fullscreen) && Ov().cfg.settings != nullptr)
    {
        Ov().cfg.settings->fullscreen = !psx::IsFullscreen();
        SaveCurrentSettings();
    }
    if (ActionHit(trig, InputAction::Screenshot))
    {
        Ov().pending_screenshot = true;
    }
    if (ActionHit(trig, InputAction::PrevSlot))
    {
        Ov().active_slot = (Ov().active_slot <= 1) ? kSaveStateSlotCount : (Ov().active_slot - 1);
        PushToast(std::format("Quick Slot {}", Ov().active_slot));
    }
    if (ActionHit(trig, InputAction::NextSlot))
    {
        Ov().active_slot = (Ov().active_slot >= kSaveStateSlotCount) ? 1 : (Ov().active_slot + 1);
        PushToast(std::format("Quick Slot {}", Ov().active_slot));
    }
    if (ActionHit(trig, InputAction::QuickSave))
    {
        DoSaveSlot(Ov().active_slot);
    }
    if (ActionHit(trig, InputAction::QuickLoad))
    {
        DoLoadSlot(Ov().active_slot);
    }
}

void CycleFastForwardSpeed()
{
    if (Ov().cfg.settings == nullptr)
    {
        return;
    }
    static constexpr std::array<unsigned, 5> kCycle = {2U, 3U, 4U, 8U, kUncappedFastForwardSpeed};
    std::size_t idx = 0U;
    for (std::size_t i = 0; i < kCycle.size(); ++i)
    {
        if (kCycle[i] == Ov().cfg.settings->fast_forward_speed)
        {
            idx = (i + 1U) % kCycle.size();
            break;
        }
    }
    Ov().cfg.settings->fast_forward_speed = kCycle[idx];
    SaveCurrentSettings();
    PushToast(FormatFastForwardLabel(kCycle[idx]));
}

void CycleMetricsHudMode()
{
    if (Ov().cfg.settings == nullptr)
    {
        return;
    }
    Ov().cfg.settings->metrics_hud_mode =
        (Ov().cfg.settings->metrics_hud_mode + 1) % kMetricsHudModeCount;
    Ov().cfg.settings->show_fps = (Ov().cfg.settings->metrics_hud_mode > 0);
    SaveCurrentSettings();
    static constexpr std::array<const char*, kMetricsHudModeCount> kNames = {
        "Metrics HUD: Off", "Metrics HUD: Horizontal Bar", "Metrics HUD: Compact",
        "Metrics HUD: Frametime Graph", "Metrics HUD: Full Systems"};
    PushToast(kNames[static_cast<std::size_t>(Ov().cfg.settings->metrics_hud_mode)]);
}

void HandleSessionHotkeys(std::uint32_t trig)
{
    if (ActionHit(trig, InputAction::Rewind))
    {
        if (Ov().mode == OverlayMode::RewindBar)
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
        if (Ov().mode == OverlayMode::QuickPause)
        {
            CloseAllMenus();
        }
        else if (Ov().mode == OverlayMode::Hidden)
        {
            SetMode(OverlayMode::QuickPause);
        }
    }
    if (ActionHit(trig, InputAction::SoftReset))
    {
        OpenMenuOnTab(OverlayTab::ControlsSystem);
        Ov().confirm_reset_open = true;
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
    if (Ov().rebind.active || HandleMenuAndHelpHotkeys(router.shell_triggers))
    {
        return;
    }
    HandleSlotAndCaptureHotkeys(router.shell_triggers);
    HandleSessionHotkeys(router.shell_triggers);
}

void UpdateFastForward(const RouterOutput& router)
{
    if (Ov().cfg.settings == nullptr || Ov().mode != OverlayMode::Hidden)
    {
        return;
    }
    const bool ff_down = ActionHit(router.shell_active, InputAction::FastForward);
    const bool ff_trig = ActionHit(router.shell_triggers, InputAction::FastForward);
    const bool prev_ff = Ov().fast_forward_active;
    if (Ov().cfg.settings->fast_forward_toggle)
    {
        if (ff_trig)
        {
            Ov().fast_forward_toggled = !Ov().fast_forward_toggled;
        }
        Ov().fast_forward_active = Ov().fast_forward_toggled;
    }
    else
    {
        Ov().fast_forward_active = ff_down;
    }
    if (Ov().fast_forward_active != prev_ff)
    {
        SyncEffectiveAudio();
        SyncEffectiveVsync();
        if (Ov().cfg.settings->fast_forward_toggle)
        {
            PushToast(Ov().fast_forward_active
                          ? FormatFastForwardLabel(Ov().cfg.settings->fast_forward_speed)
                          : "Normal Speed");
        }
    }
}

void UpdateFastForwardAndRadial(const RouterOutput& router)
{
    UpdateFastForward(router);
    if (router.radial_held && !Ov().prev_radial_held && Ov().mode == OverlayMode::Hidden)
    {
        SetMode(OverlayMode::Radial);
    }
    else if (!router.radial_held && Ov().prev_radial_held && Ov().mode == OverlayMode::Radial)
    {
        ExecuteRadialSelection(Ov().radial.hovered);
    }
    Ov().prev_radial_held = router.radial_held;
}

bool ComputeScrubStep(int dir, float dt_sec)
{
    if (dir == 0)
    {
        Ov().scrub_dir = 0;
        return false;
    }
    if (dir != Ov().scrub_dir)
    {
        Ov().scrub_dir = dir;
        Ov().scrub_repeat_timer = kScrubRepeatDelaySec;
        return true;
    }
    Ov().scrub_repeat_timer -= dt_sec;
    if (Ov().scrub_repeat_timer <= 0.0F)
    {
        Ov().scrub_repeat_timer = kScrubRepeatStepSec;
        return true;
    }
    return false;
}

void StepRewindCursor(int dir)
{
    const std::size_t max_idx = Ov().rewind.Size() - 1U;
    if (dir < 0 && Ov().rewind_cursor > 0U)
    {
        --Ov().rewind_cursor;
        PreviewRewindCursor();
    }
    else if (dir > 0 && Ov().rewind_cursor < max_idx)
    {
        ++Ov().rewind_cursor;
        PreviewRewindCursor();
    }
}

void UpdateRewindScrubInput(float dt_sec)
{
    if (Ov().mode != OverlayMode::RewindBar || Ov().rewind.Size() == 0U)
    {
        return;
    }
    const PadDeviceState pad = ActivePadState();
    const OverlayKeyNav keys{
        .left = ImGui::IsKeyDown(ImGuiKey_LeftArrow),
        .right = ImGui::IsKeyDown(ImGuiKey_RightArrow),
    };
    const OverlayNavInput nav = ResolveOverlayNav(pad, keys, Ov().bindings.sticks.left_deadzone);
    const bool go_left = nav.left || pad.buttons[static_cast<std::size_t>(PadToken::LeftShoulder)];
    const bool go_right =
        nav.right || pad.buttons[static_cast<std::size_t>(PadToken::RightShoulder)];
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

void OpenConfigFolder()
{
    const std::filesystem::path dir =
        !Ov().cfg.settings_file.empty() ? Ov().cfg.settings_file.parent_path() : Ov().cfg.save_dir;
    if (dir.empty())
    {
        return;
    }
    const std::string url = "file://" + dir.string();
    if (!SDL_OpenURL(url.c_str()))
    {
        PushToast("Could not open config folder", theme::kDanger);
    }
}

void ResetAllToVanillaDefaults()
{
    if (Ov().cfg.settings != nullptr)
    {
        const std::filesystem::path saved_disc = Ov().cfg.settings->disc;
        *Ov().cfg.settings = Settings{};
        Ov().cfg.settings->disc = saved_disc;
        if (Ov().cfg.cheats != nullptr)
        {
            Ov().cfg.cheats->SetSettings(Ov().cfg.settings->cheats);
        }
        SaveCurrentSettings();
    }
    Ov().bindings = DefaultKeybindings();
    Ov().rebind.Cancel();
    SaveCurrentKeybindings();
    PushToast("Reset to vanilla defaults", theme::kAccent);
}

void DrawSessionActionButtons()
{
    if (DrawSecondaryButton("Take PNG Screenshot (F12)"))
    {
        Ov().pending_screenshot = true;
    }
    ImGui::SameLine();
    if (DrawSecondaryButton("Open Rewind Timeline (F4)"))
    {
        OpenRewindBar();
    }
    ImGui::SameLine();
    if (DrawSecondaryButton("Open Config Folder"))
    {
        OpenConfigFolder();
    }
    if (DrawSecondaryButton("Reset to Vanilla Defaults"))
    {
        ResetAllToVanillaDefaults();
    }
    ImGui::SameLine();
    if (DrawDangerButton("Soft Reset (Ctrl+R)"))
    {
        Ov().confirm_reset_open = true;
    }
    ImGui::SameLine();
    if (DrawDangerButton("Exit Game"))
    {
        psx::RequestQuit();
    }
}

void DrawSessionActionsCard()
{
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(kSystemCardPad, kSystemCardPad));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, kSystemCardRounding);
    if (ImGui::BeginChild("##sys_actions", ImVec2(0.0F, 0.0F),
                          ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY |
                              ImGuiChildFlags_NavFlattened))
    {
        PushUiFont(Ov().fonts.semibold);
        ImGui::TextColored(theme::kAccent, "SESSION & SYSTEM");
        PopUiFont(Ov().fonts.semibold);
        ImGui::Dummy(ImVec2(0.0F, kSectionGap));
        DrawSessionActionButtons();
    }
    ImGui::EndChild();
    ImGui::PopStyleVar(2);
}

void DrawGameplayTab()
{
    DrawSectionHeader(Ov().fonts, "Gameplay",
                      "Fast-forward, rewind history, quality of life, and startup behavior.");
    if (Ov().cfg.settings != nullptr &&
        DrawGameplaySettingsCard(Ov().fonts, *Ov().cfg.settings, &Ov().metrics))
    {
        SaveCurrentSettings();
    }
}

void DrawResetConfirmModal()
{
    if (!Ov().confirm_reset_open)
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
        const std::string_view title = (Ov().cfg.game != nullptr && !Ov().cfg.game->title.empty())
                                           ? Ov().cfg.game->title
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
        if (DrawSecondaryButton("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape) ||
            ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight))
        {
            Ov().confirm_reset_open = false;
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
    if (Ov().tab != t)
    {
        Ov().tab = t;
        Ov().focus_first_item = true;
    }
    if (t == OverlayTab::Saves)
    {
        RefreshSlotSummaries();
    }
}

void DrawRailTabButton(OverlayTab t, float height)
{
    const char* label = kTabNames[static_cast<std::size_t>(t)];
    if (DrawRailItem(label, Ov().tab == t, height))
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
                          ImGuiChildFlags_Borders | ImGuiChildFlags_NavFlattened))
    {
        for (std::size_t i = 0; i < kTabNames.size(); ++i)
        {
            if (i > 0U)
            {
                ImGui::SameLine();
            }
            const auto t = static_cast<OverlayTab>(i);
            const bool active = (Ov().tab == t);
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
    if (ImGui::BeginChild("##rail", ImVec2(kRailWidth * scale, 0.0F),
                          ImGuiChildFlags_Borders | ImGuiChildFlags_NavFlattened))
    {
        const std::string_view short_name =
            (Ov().cfg.game != nullptr && !Ov().cfg.game->short_name.empty())
                ? Ov().cfg.game->short_name
                : std::string_view("GAME");
        const std::string_view serial = (Ov().cfg.game != nullptr && !Ov().cfg.game->serial.empty())
                                            ? Ov().cfg.game->serial
                                            : std::string_view("PSX");
        PushUiFont(Ov().fonts.title);
        ImGui::TextColored(theme::kTextPrimary, "%.*s", static_cast<int>(short_name.size()),
                           short_name.data());
        PopUiFont(Ov().fonts.title);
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
    DrawSaveStatesView(Ov().fonts, Ov().slots, Ov().active_slot, save_req, load_req, del_req);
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

void DrawControlsSystemTab()
{
    bool reset_req = false;
    if (DrawControlsAndHelpView(Ov().fonts, Ov().bindings, Ov().rebind, reset_req))
    {
        SaveCurrentKeybindings();
    }
    if (reset_req)
    {
        Ov().bindings = DefaultKeybindings();
        Ov().rebind.Cancel();
        SaveCurrentKeybindings();
        PushToast("Controls reset to defaults", theme::kAccent);
    }
    DrawSessionActionsCard();
    ImGui::Dummy(ImVec2(0.0F, kSectionGap));
    DrawPerformanceView(Ov().fonts, Ov().metrics);
}

void DrawCurrentTabBody()
{
    switch (Ov().tab)
    {
    case OverlayTab::Saves:
        DrawSaveStatesTab();
        break;
    case OverlayTab::Video:
        if (Ov().cfg.settings != nullptr && DrawVideoSettingsView(Ov().fonts, *Ov().cfg.settings))
        {
            SaveCurrentSettings();
        }
        break;
    case OverlayTab::Audio:
        if (Ov().cfg.settings != nullptr && DrawAudioSettingsView(Ov().fonts, *Ov().cfg.settings))
        {
            SaveCurrentSettings();
        }
        break;
    case OverlayTab::Gameplay:
        DrawGameplayTab();
        break;
    case OverlayTab::Cheats:
        if (Ov().cfg.settings != nullptr &&
            DrawCheatsView(Ov().fonts, Ov().cfg.settings->cheats, Ov().cfg.cheats))
        {
            SaveCurrentSettings();
        }
        break;
    case OverlayTab::ControlsSystem:
        DrawControlsSystemTab();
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
    if (ImGui::BeginChild("##content", ImVec2(0.0F, 0.0F), ImGuiChildFlags_NavFlattened))
    {
        const float avail_w = ImGui::GetContentRegionAvail().x;
        const float col_w = std::min(avail_w, kMaxContentWidth * scale);
        if (avail_w > col_w)
        {
            ImGui::SetCursorPosX(ImGui::GetCursorPosX() + ((avail_w - col_w) * kHalf));
        }
        ImGui::BeginGroup();
        ImGui::PushItemWidth(col_w);
        if (Ov().focus_first_item)
        {
            ImGui::SetKeyboardFocusHere();
            Ov().focus_first_item = false;
        }
        DrawCurrentTabBody();
        ImGui::PopItemWidth();
        ImGui::EndGroup();
    }
    ImGui::EndChild();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
}

void DrawMainMenuPromptBar()
{
    if (Ov().last_input_gamepad)
    {
        const std::array<PromptHint, 5> hints = {{
            {glyphs::kDpad, "Navigate"},
            {glyphs::kPsCross, "Confirm"},
            {glyphs::kPsCircle, "Back"},
            {glyphs::kPsL1, "Switch Tab"},
            {glyphs::kStart, "Resume"},
        }};
        DrawPromptBar(Ov().fonts, hints);
        return;
    }
    const std::array<PromptHint, 4> hints = {{
        {"Arrows / WASD", "Navigate"},
        {"Enter", "Confirm"},
        {"Q / E", "Switch Tab"},
        {"Esc", "Resume"},
    }};
    DrawPromptBar(Ov().fonts, hints);
}

void DrawMainMenuShell()
{
    if (Ov().menu_alpha <= kMinVisibleAlpha)
    {
        return;
    }
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    const float scale = ResponsiveUiScale(display);
    DrawBackdropVignette(ImGui::GetBackgroundDrawList(), display, Ov().menu_alpha, false);

    ImGui::SetNextWindowPos(ImVec2(0.0F, 0.0F), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(display.x, std::max(1.0F, display.y - kFooterBarHeight)),
                             ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, Ov().menu_alpha);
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
    DrawMainMenuPromptBar();
}

void StepMenuTab(int delta)
{
    if (Ov().confirm_reset_open)
    {
        return;
    }
    const int tab_count = static_cast<int>(OverlayTab::Count);
    const int cur = static_cast<int>(Ov().tab);
    const auto target = static_cast<OverlayTab>((cur + delta + tab_count) % tab_count);
    const OverlayTab wrapped = (delta < 0) ? OverlayTab::ControlsSystem : OverlayTab::Saves;
    SelectOverlayTab(target == OverlayTab::Resume ? wrapped : target);
}

bool PadRising(const PadDeviceState& pad, PadToken token, bool& prev)
{
    const bool down = pad.buttons[static_cast<std::size_t>(token)];
    const bool hit = down && !prev;
    prev = down;
    return hit;
}

void HandleMenuCloseShortcuts(bool circle_hit, bool start_hit)
{
    if (ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId) || ImGui::IsAnyItemActive())
    {
        return;
    }
    if (circle_hit)
    {
        if (Ov().confirm_reset_open)
        {
            Ov().confirm_reset_open = false;
        }
        else
        {
            CloseAllMenus();
        }
    }
    if (start_hit && !Ov().confirm_reset_open)
    {
        CloseAllMenus();
    }
}

void UpdateMenuGamepadShortcuts()
{
    if (Ov().mode != OverlayMode::MainMenu || Ov().rebind.active)
    {
        return;
    }
    const PadDeviceState pad = ActivePadState();
    const bool circle_hit = PadRising(pad, PadToken::East, Ov().prev_circle_down);
    const bool l1_hit = PadRising(pad, PadToken::LeftShoulder, Ov().prev_l1_down);
    const bool r1_hit = PadRising(pad, PadToken::RightShoulder, Ov().prev_r1_down);
    const bool start_hit = PadRising(pad, PadToken::Start, Ov().prev_start_down);
    HandleMenuCloseShortcuts(circle_hit, start_hit);
    const bool prev_tab_hit = l1_hit || ImGui::IsKeyPressed(ImGuiKey_Q, false);
    const bool next_tab_hit = r1_hit || ImGui::IsKeyPressed(ImGuiKey_E, false);
    const int step =
        CImGuiNav::TabStepDelta(prev_tab_hit, next_tab_hit, ImGui::GetIO().WantTextInput);
    if (step != 0)
    {
        StepMenuTab(step);
    }
}

std::string_view CurrentActiveOverlayName()
{
    if (Ov().cfg.machine == nullptr)
    {
        return {};
    }
    const auto installed = Ov().cfg.machine->Images().Installed();
    if (installed.empty() || installed.back()->name == nullptr)
    {
        return {};
    }
    return installed.back()->name;
}

void RefreshMetricsTracker()
{
    if (Ov().cfg.metrics == nullptr)
    {
        return;
    }
    Ov().cfg.metrics->SetInputPollUs(Ov().metrics.gamepad_poll_us);
    Ov().cfg.metrics->SetActiveOverlay(CurrentActiveOverlayName());
    Ov().metrics.tracker = Ov().cfg.metrics;
    Ov().metrics.summary = Ov().cfg.metrics->ComputeSummary();
}

bool IsMetricsOverlayVisible()
{
    if (Ov().mode == OverlayMode::MainMenu && Ov().tab == OverlayTab::ControlsSystem)
    {
        return true;
    }
    return Ov().cfg.settings != nullptr && Ov().cfg.settings->metrics_hud_mode > 0 &&
           Ov().mode != OverlayMode::MainMenu;
}

void RefreshLiveMetrics(std::uint64_t now_ns)
{
    if (!IsMetricsOverlayVisible())
    {
        return;
    }
    if (Ov().last_metrics_refresh_ns != 0U &&
        (now_ns - Ov().last_metrics_refresh_ns) < kMetricsRefreshNs)
    {
        return;
    }
    Ov().last_metrics_refresh_ns = now_ns;
    const psx::VideoStats vs = psx::GetVideoStats();
    const psx::DisplayViewport vp = psx::GetDisplayViewport();
    Ov().metrics.audio = psx::GetAudioStats();
    Ov().metrics.internal_res = vs.internal_res;
    Ov().metrics.display_w = static_cast<std::uint32_t>(std::max(1, vp.disp_w));
    Ov().metrics.display_h = static_cast<std::uint32_t>(std::max(1, vp.disp_h));
    Ov().metrics.gpu_batches = vs.gpu_batches;
    Ov().metrics.gpu_triangles = vs.gpu_triangles;
    Ov().metrics.gpu_hazard_flushes = vs.gpu_hazard_flushes;
    Ov().metrics.driver_vsync = vs.driver_vsync;
    Ov().metrics.is_pal = psx::IsPalVideoMode();
    const core::ProcessSystemStats sys = core::SampleProcessSystemStats();
    Ov().metrics.ram_used_mb = static_cast<float>(sys.rss_bytes) / kBytesPerMb;
    Ov().metrics.vram_used_mb = static_cast<float>(vs.vram_used_bytes) / kBytesPerMb;
    Ov().metrics.process_cpu_pct = sys.cpu_usage_pct;
    Ov().metrics.cd_cache_hit_pct =
        Ov().cfg.disc != nullptr ? static_cast<float>(Ov().cfg.disc->CacheStats().HitRatePct())
                                 : 0.0F;
    Ov().metrics.input_gamepad = Ov().last_input_gamepad;
    Ov().metrics.connected_gamepads =
        Ov().cfg.input != nullptr ? Ov().cfg.input->ConnectedGamepadCount() : 0;
    Ov().metrics.gamepad_poll_us =
        Ov().cfg.input != nullptr ? Ov().cfg.input->LastGamepadPollUs() : 0.0F;
    RefreshMetricsTracker();
    Ov().metrics.rewind_used_mb = static_cast<float>(Ov().rewind.MemoryBytes()) / kBytesPerMb;
    Ov().metrics.rewind_frames = Ov().rewind.Size();
    Ov().metrics.rewind_seconds = 0.0F;
    if (Ov().rewind.Size() > 1U)
    {
        const auto oldest = Ov().rewind.VSyncAt(0U).value_or(0U);
        const auto newest = Ov().rewind.VSyncAt(Ov().rewind.Size() - 1U).value_or(oldest);
        Ov().metrics.rewind_seconds =
            static_cast<float>(newest >= oldest ? newest - oldest : 0U) / kNtscVBlanksPerSec;
    }
}

void OnGpuInit(SDL_Window* window, SDL_GPUDevice* device)
{
    if (s_active_ov == nullptr)
    {
        return;
    }
    if (Ov().prev_init != nullptr)
    {
        Ov().prev_init(window, device);
    }
    if (window == nullptr || device == nullptr || Ov().gpu_ready)
    {
        return;
    }
    SDL_GPUTextureFormat target_format = SDL_GetGPUSwapchainTextureFormat(device, window);
    if (target_format == SDL_GPU_TEXTUREFORMAT_INVALID)
    {
        target_format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    }
    Ov().window = window;
    Ov().device = device;
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    CImGuiNav::ConfigureIO(io);
    Ov().fonts = LoadUiFonts(io);
    if (Ov().cfg.settings != nullptr && Ov().cfg.settings->window_width > 0U &&
        Ov().cfg.settings->window_height > 0U && !psx::IsFullscreen())
    {
        SDL_SetWindowSize(window, static_cast<int>(Ov().cfg.settings->window_width),
                          static_cast<int>(Ov().cfg.settings->window_height));
    }
    const float dpi_scale = SDL_GetWindowDisplayScale(window);
    int win_w = 0;
    int win_h = 0;
    SDL_GetWindowSize(window, &win_w, &win_h);
    SyncResponsiveUiScale(ImVec2(static_cast<float>(win_w), static_cast<float>(win_h)), dpi_scale,
                          Ov().applied_ui_scale);
    ImGui_ImplSDL3_InitForSDLGPU(window);
    ImGui_ImplSDL3_SetGamepadMode(ImGui_ImplSDL3_GamepadMode_Manual, nullptr, 0);
    ImGui_ImplSDLGPU3_InitInfo info{};
    info.Device = device;
    info.ColorTargetFormat = target_format;
    info.MSAASamples = SDL_GPU_SAMPLECOUNT_1;
    if (ImGui_ImplSDLGPU3_Init(&info))
    {
        Ov().gpu_ready = true;
        RefreshSlotSummaries();
    }
    ApplyOverlayRuntimeSettings();
}

void HandleWindowFocusOrScale(const SDL_Event& event)
{
    if (event.type == SDL_EVENT_WINDOW_FOCUS_LOST)
    {
        Ov().window_focused = false;
        Ov().focus_paused = Ov().cfg.settings != nullptr && Ov().cfg.settings->pause_on_focus_loss;
        SyncEffectiveAudio();
    }
    else if (event.type == SDL_EVENT_WINDOW_FOCUS_GAINED)
    {
        Ov().window_focused = true;
        Ov().focus_paused = false;
        SyncEffectiveAudio();
    }
    else if (event.type == SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED && Ov().gpu_ready &&
             Ov().window != nullptr)
    {
        Ov().applied_ui_scale = 0.0F;
    }
    else if (event.type == SDL_EVENT_WINDOW_RESIZED && Ov().cfg.settings != nullptr &&
             !psx::IsFullscreen() && event.window.data1 > 0 && event.window.data2 > 0)
    {
        Ov().cfg.settings->window_width = static_cast<unsigned>(event.window.data1);
        Ov().cfg.settings->window_height = static_cast<unsigned>(event.window.data2);
        SaveCurrentSettings();
    }
}

bool IsInteractiveInputEvent(Uint32 type)
{
    return type == SDL_EVENT_KEY_DOWN || type == SDL_EVENT_KEY_UP || type == SDL_EVENT_TEXT_INPUT ||
           type == SDL_EVENT_GAMEPAD_BUTTON_DOWN || type == SDL_EVENT_GAMEPAD_BUTTON_UP ||
           type == SDL_EVENT_GAMEPAD_AXIS_MOTION;
}

void UpdateLastInputDevice(Uint32 type)
{
    if (type == SDL_EVENT_GAMEPAD_BUTTON_DOWN || type == SDL_EVENT_GAMEPAD_AXIS_MOTION)
    {
        Ov().last_input_gamepad = true;
    }
    else if (type == SDL_EVENT_KEY_DOWN || type == SDL_EVENT_MOUSE_BUTTON_DOWN)
    {
        Ov().last_input_gamepad = false;
    }
}

void HandleBootSdlEvent(const SDL_Event& event)
{
    if (event.type == SDL_EVENT_DROP_FILE && event.drop.data != nullptr &&
        Ov().boot_phase == BootPhase::Picker)
    {
        const std::scoped_lock lock(Ov().boot.dialog_mutex);
        Ov().boot.pending_path = event.drop.data;
    }
    else if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_ESCAPE)
    {
        Ov().boot.dismissed = true;
    }
    if (Ov().gpu_ready)
    {
        ImGui_ImplSDL3_ProcessEvent(&event);
    }
}

void OnSdlEvent(const SDL_Event* event, [[maybe_unused]] void* userdata)
{
    if (s_active_ov == nullptr || event == nullptr)
    {
        return;
    }
    HandleWindowFocusOrScale(*event);
    UpdateLastInputDevice(event->type);
    if (Ov().boot_phase != BootPhase::Running)
    {
        HandleBootSdlEvent(*event);
        return;
    }
    if (Ov().rebind.active)
    {
        if (Ov().rebind.HandleSdlEvent(event, Ov().bindings))
        {
            SaveCurrentKeybindings();
            PushToast("Binding updated", theme::kAccent);
        }
        return;
    }
    if (event->type == SDL_EVENT_GAMEPAD_ADDED || event->type == SDL_EVENT_GAMEPAD_REMOVED)
    {
        return;
    }
    if (Ov().gpu_ready && (!IsInteractiveInputEvent(event->type) || IsInteractiveMode(Ov().mode)))
    {
        ImGui_ImplSDL3_ProcessEvent(event);
    }
}

void TickTimersAndToasts(float dt_sec)
{
    const float target_alpha = (Ov().mode == OverlayMode::MainMenu) ? 1.0F : 0.0F;
    const float step = kFadeSpeedPerSec * dt_sec;
    if (Ov().menu_alpha < target_alpha)
    {
        Ov().menu_alpha = std::min(target_alpha, Ov().menu_alpha + step);
    }
    else if (Ov().menu_alpha > target_alpha)
    {
        Ov().menu_alpha = std::max(target_alpha, Ov().menu_alpha - step);
    }
    if (Ov().intro_fade_active)
    {
        Ov().intro_fade_elapsed_sec += dt_sec;
        if (Ov().intro_fade_elapsed_sec >= kIntroHoldSec + kIntroFadeSec)
        {
            Ov().intro_fade_active = false;
        }
    }
    for (OsdToast& toast : Ov().toasts)
    {
        toast.remaining_sec -= dt_sec;
    }
    std::erase_if(Ov().toasts, [](const OsdToast& t) { return t.remaining_sec <= 0.0F; });
}

void DrawRewindMode(float dt_sec)
{
    UpdateRewindScrubInput(dt_sec);
    if (Ov().mode != OverlayMode::RewindBar)
    {
        return;
    }
    const std::size_t n = Ov().rewind.Size();
    const auto cur_vsync = Ov().rewind.VSyncAt(Ov().rewind_cursor).value_or(0U);
    const auto newest_vsync = n > 0U ? Ov().rewind.VSyncAt(n - 1U).value_or(cur_vsync) : 0U;
    RewindBarViewData bar{
        .frame_count = n,
        .cursor = Ov().rewind_cursor,
        .buffered_seconds = Ov().metrics.rewind_seconds,
        .offset_seconds =
            static_cast<float>(newest_vsync >= cur_vsync ? newest_vsync - cur_vsync : 0U) /
            kNtscVBlanksPerSec,
    };
    DrawRewindTimelineBar(Ov().fonts, bar);
    if (bar.changed)
    {
        Ov().rewind_cursor = bar.cursor;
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
    const PadDeviceState pad = ActivePadState();
    const OverlayKeyNav keys{
        .up = ImGui::IsKeyDown(ImGuiKey_UpArrow),
        .down = ImGui::IsKeyDown(ImGuiKey_DownArrow),
        .left = ImGui::IsKeyDown(ImGuiKey_LeftArrow),
        .right = ImGui::IsKeyDown(ImGuiKey_RightArrow),
    };
    const OverlayNavInput nav = ResolveOverlayNav(pad, keys, Ov().bindings.sticks.left_deadzone);
    bool clicked = false;
    DrawRadialQuickMenu(Ov().fonts, Ov().radial, nav.dir_x, nav.dir_y, clicked);
    const bool confirmed = ImGui::IsKeyPressed(ImGuiKey_Enter) ||
                           ImGui::IsKeyPressed(ImGuiKey_KeypadEnter) ||
                           ImGui::IsKeyPressed(ImGuiKey_GamepadFaceDown);
    const bool cancelled =
        ImGui::IsKeyPressed(ImGuiKey_Escape) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight);
    if (clicked || (confirmed && Ov().radial.hovered >= 0))
    {
        ExecuteRadialSelection(Ov().radial.hovered);
    }
    else if (cancelled)
    {
        CloseAllMenus();
    }
}

void OnBootDialogResult(void* userdata, const char* const* filelist, int filter)
{
    (void)filter;
    auto* boot = static_cast<BootPromptState*>(userdata);
    if (boot == nullptr || filelist == nullptr || filelist[0] == nullptr)
    {
        return;
    }
    const std::scoped_lock lock(boot->dialog_mutex);
    boot->pending_path = filelist[0];
}

void DrawBootPickerButtons()
{
    constexpr float kButtonHeight = 36.0F;
    static constexpr std::array<SDL_DialogFileFilter, 2> kFilters = {{
        {"PlayStation disc images", "cue;bin;iso;img"},
        {"All files", "*"},
    }};
    if (DrawPrimaryButton("Choose Disc Image...", ImVec2(0.0F, kButtonHeight)))
    {
        SDL_ShowOpenFileDialog(OnBootDialogResult, &Ov().boot, Ov().window, kFilters.data(),
                               static_cast<int>(kFilters.size()), nullptr, false);
    }
    ImGui::SameLine();
    if (DrawSecondaryButton("Choose Folder...", ImVec2(0.0F, kButtonHeight)))
    {
        SDL_ShowOpenFolderDialog(OnBootDialogResult, &Ov().boot, Ov().window, nullptr, false);
    }
    ImGui::SameLine();
    if (DrawDangerButton("Exit", ImVec2(0.0F, kButtonHeight)))
    {
        Ov().boot.dismissed = true;
    }
}

void DrawBootFatalButtons()
{
    constexpr float kButtonHeight = 36.0F;
    if (!Ov().boot.log_path.empty())
    {
        if (DrawSecondaryButton("Copy Log Path", ImVec2(0.0F, kButtonHeight)))
        {
            SDL_SetClipboardText(Ov().boot.log_path.c_str());
        }
        ImGui::SameLine();
    }
    if (DrawPrimaryButton("Close", ImVec2(0.0F, kButtonHeight)))
    {
        Ov().boot.dismissed = true;
    }
}

void DrawBootPromptBar(bool is_fatal)
{
    if (is_fatal)
    {
        const std::array<PromptHint, 2> hints = {{
            {"Enter", "Close"},
            {"Esc", "Exit"},
        }};
        DrawPromptBar(Ov().fonts, hints);
        return;
    }
    const std::array<PromptHint, 3> hints = {{
        {"Drop", "Disc / Folder"},
        {"Enter", "Browse"},
        {"Esc", "Exit"},
    }};
    DrawPromptBar(Ov().fonts, hints);
}

void DrawBootCardBody(std::string_view heading, std::string_view subtitle, std::string_view message,
                      bool is_fatal)
{
    constexpr float kStripeHeight = 3.0F;
    const ImVec2 wp = ImGui::GetWindowPos();
    const ImVec2 ws = ImGui::GetWindowSize();
    ImGui::GetWindowDrawList()->AddRectFilled(
        wp, ImVec2(wp.x + ws.x, wp.y + kStripeHeight),
        ImGui::ColorConvertFloat4ToU32(is_fatal ? theme::kDanger : theme::kAccent));
    PushUiFont(Ov().fonts.title);
    ImGui::TextUnformatted(heading.data(), heading.data() + heading.size());
    PopUiFont(Ov().fonts.title);
    if (!subtitle.empty())
    {
        ImGui::TextDisabled("%.*s", static_cast<int>(subtitle.size()), subtitle.data());
    }
    ImGui::Spacing();
    ImGui::PushTextWrapPos(0.0F);
    ImGui::TextUnformatted(message.data(), message.data() + message.size());
    ImGui::PopTextWrapPos();
    ImGui::Spacing();
    DrawHairlineDivider();
    ImGui::Spacing();
    if (is_fatal)
    {
        DrawBootFatalButtons();
    }
    else
    {
        DrawBootPickerButtons();
    }
}

void DrawBootCardFrame(std::string_view heading, std::string_view subtitle,
                       std::string_view message, bool is_fatal)
{
    constexpr float kMinCardWidth = 340.0F;
    constexpr float kMaxCardWidth = 580.0F;
    constexpr float kCardWidthFrac = 0.72F;
    constexpr float kCardPad = 24.0F;
    constexpr float kCardMargin = 24.0F;
    constexpr ImGuiWindowFlags kFlags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                                        ImGuiWindowFlags_NoResize |
                                        ImGuiWindowFlags_AlwaysAutoResize;

    const ImVec2 display = ImGui::GetIO().DisplaySize;
    DrawBackdropVignette(ImGui::GetBackgroundDrawList(), display, 1.0F, true);
    const float max_w = std::max(kMinCardWidth, display.x - (kCardMargin * 2.0F));
    const float card_w =
        std::clamp(display.x * kCardWidthFrac, kMinCardWidth, std::min(kMaxCardWidth, max_w));
    const float usable_h = std::max(1.0F, display.y - kFooterBarHeight);
    ImGui::SetNextWindowPos(ImVec2(display.x * kHalf, usable_h * kHalf), ImGuiCond_Always,
                            ImVec2(kHalf, kHalf));
    ImGui::SetNextWindowSizeConstraints(ImVec2(card_w, 0.0F),
                                        ImVec2(card_w, std::max(1.0F, usable_h - kCardMargin)));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(kCardPad, kCardPad));
    if (ImGui::Begin("##boot_card", nullptr, kFlags))
    {
        DrawBootCardBody(heading, subtitle, message, is_fatal);
    }
    ImGui::End();
    ImGui::PopStyleVar();
    DrawBootPromptBar(is_fatal);
}

void DrawHudOverlays()
{
    if (Ov().cfg.settings != nullptr)
    {
        const float flash_damp =
            Ov().cfg.settings->flash_reduction ? psx::GetFlashDampAlpha() : 0.0F;
        DrawDisplayPostEffects(psx::GetDisplayViewport(), Ov().cfg.settings->post_shader,
                               flash_damp);
    }
    const int hud_mode = Ov().cfg.settings != nullptr ? Ov().cfg.settings->metrics_hud_mode : 0;
    if (Ov().cfg.settings != nullptr && (hud_mode > 0 || Ov().fast_forward_active) &&
        Ov().mode != OverlayMode::MainMenu)
    {
        DrawPerfHudPill(Ov().fonts, Ov().metrics, hud_mode, Ov().fast_forward_active,
                        Ov().cfg.settings->fast_forward_speed);
    }
    if (Ov().cfg.settings != nullptr && Ov().cfg.settings->input_display &&
        Ov().mode != OverlayMode::MainMenu)
    {
        DrawInputDisplayHud(Ov().fonts, Ov().last_game_pad);
    }
    DrawOsdToasts(Ov().fonts, Ov().toasts);
    if (Ov().intro_fade_active)
    {
        float alpha = 1.0F;
        if (Ov().intro_fade_elapsed_sec > kIntroHoldSec)
        {
            const float t = std::clamp(
                (Ov().intro_fade_elapsed_sec - kIntroHoldSec) / kIntroFadeSec, 0.0F, 1.0F);
            const float inv = 1.0F - t;
            alpha = inv * inv;
        }
        const ImVec2 display = ImGui::GetIO().DisplaySize;
        ImGui::GetForegroundDrawList()->AddRectFilled(
            ImVec2(0.0F, 0.0F), display,
            ImGui::ColorConvertFloat4ToU32(ImVec4(0.0F, 0.0F, 0.0F, alpha)));
    }
}

void DrawActiveOverlayLayers(float dt)
{
    if (Ov().boot_phase == BootPhase::Picker)
    {
        DrawBootCardFrame(Ov().boot.title, Ov().boot.subtitle, Ov().boot.message, false);
        return;
    }
    if (Ov().boot_phase == BootPhase::Fatal)
    {
        DrawBootCardFrame(Ov().boot.title, Ov().boot.subtitle, Ov().boot.message, true);
        return;
    }
    DrawMainMenuShell();
    UpdateMenuGamepadShortcuts();

    if (Ov().mode == OverlayMode::RewindBar)
    {
        DrawRewindMode(dt);
    }
    else if (Ov().mode == OverlayMode::Radial)
    {
        DrawRadialMode();
    }
    else if (Ov().mode == OverlayMode::QuickPause)
    {
        DrawPausedPill(Ov().fonts);
    }
    DrawHudOverlays();
}

void OnOverlayFrame()
{
    if (s_active_ov == nullptr)
    {
        return;
    }
    if (Ov().prev_frame != nullptr)
    {
        Ov().prev_frame();
    }
    if (!Ov().gpu_ready)
    {
        return;
    }
    const std::uint64_t now_ns = SDL_GetTicksNS();
    const float dt = Ov().last_tick_ns == 0U
                         ? kDefaultFrameDtSec
                         : std::clamp(static_cast<float>(now_ns - Ov().last_tick_ns) * kNsToSec,
                                      0.0F, kMaxFrameDtSec);
    Ov().last_tick_ns = now_ns;
    TickTimersAndToasts(dt);
    FlushPendingSettingsSave(false, now_ns);
    RefreshLiveMetrics(now_ns);

    const PadDeviceState pad = ActivePadState();
    if (Ov().rebind.active && Ov().rebind.PollGamepadCapture(pad, Ov().bindings))
    {
        SaveCurrentKeybindings();
        PushToast("Gamepad binding updated", theme::kAccent);
    }

    ImGui_ImplSDLGPU3_NewFrame();
    ImGui_ImplSDL3_NewFrame();
    const bool has_pad = Ov().cfg.input != nullptr && Ov().cfg.input->ConnectedGamepadCount() > 0;
    SyncGamepadNavToImGui(ImGui::GetIO(), pad, has_pad,
                          IsInteractiveMode(Ov().mode) && !Ov().rebind.active,
                          Ov().bindings.sticks.left_deadzone);
    const float dpi = Ov().window != nullptr ? SDL_GetWindowDisplayScale(Ov().window) : 1.0F;
    SyncResponsiveUiScale(ImGui::GetIO().DisplaySize, dpi, Ov().applied_ui_scale);
    ImGui::NewFrame();
    DrawActiveOverlayLayers(dt);
    ImGui::Render();
}

void OnGpuPrepare(SDL_GPUCommandBuffer* cmd)
{
    if (s_active_ov == nullptr)
    {
        return;
    }
    if (Ov().prev_prepare != nullptr)
    {
        Ov().prev_prepare(cmd);
    }
    if (!Ov().gpu_ready)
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
    if (s_active_ov == nullptr)
    {
        return;
    }
    if (Ov().prev_render != nullptr)
    {
        Ov().prev_render(cmd, pass);
    }
    if (!Ov().gpu_ready)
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
    if (s_active_ov == nullptr)
    {
        return;
    }
    if (Ov().gpu_ready)
    {
        ReleaseSlotTextures();
        ImGui_ImplSDLGPU3_Shutdown();
        ImGui_ImplSDL3_Shutdown();
        ImGui::DestroyContext();
        Ov().gpu_ready = false;
    }
    Ov().window = nullptr;
    Ov().device = nullptr;
    if (Ov().prev_destroy != nullptr)
    {
        Ov().prev_destroy();
    }
}

void MaybeCaptureRewindSnapshot()
{
    if (Ov().cfg.machine == nullptr || Ov().cfg.settings == nullptr ||
        !Ov().cfg.settings->rewind_enabled || Ov().mode != OverlayMode::Hidden)
    {
        return;
    }
    const std::uint64_t vsync = Ov().cfg.machine->VSync();
    if (vsync < Ov().last_rewind_vsync + kRewindCaptureIntervalVBlanks ||
        !Ov().cfg.machine->CanSnapshot())
    {
        return;
    }
    if (Ov().cfg.machine->CaptureSnapshotBytes(Ov().rewind_scratch) == psx::SnapshotError::Ok)
    {
        (void)Ov().rewind.Push(vsync, Ov().rewind_scratch);
        Ov().last_rewind_vsync = vsync;
    }
}

}

OverlayController::OverlayController() : m_state(std::make_unique<OverlayState>()) {}

OverlayController::~OverlayController()
{
    Close();
}

void OverlayController::Install(const OverlayConfig& config)
{
    Close();
    if (!m_state)
    {
        m_state = std::make_unique<OverlayState>();
    }
    s_active_ov = m_state.get();
    Ov().cfg = config;
    Ov().installed = true;
    Ov().mode = OverlayMode::Hidden;
    Ov().tab = OverlayTab::Saves;
    Ov().active_slot = 1;
    Ov().menu_alpha = 0.0F;
    Ov().intro_fade_elapsed_sec = 0.0F;
    Ov().intro_fade_active = config.settings == nullptr || config.settings->intro_fade;
    Ov().fast_forward_toggled = false;
    Ov().fast_forward_active = false;
    Ov().bindings =
        config.input != nullptr ? config.input->CurrentBindings() : DefaultKeybindings();
    const unsigned mb =
        config.settings != nullptr ? config.settings->rewind_buffer_mb : kDefaultRewindBufferMb;
    Ov().rewind = psx::RewindBuffer(
        psx::RewindConfig{.max_memory_bytes = static_cast<std::size_t>(mb) * kMbBytes});
    Ov().metrics.rewind_budget_mb = static_cast<float>(mb);
    Ov().metrics.tracker = config.metrics;

    Ov().prev_init = psx::SetOverlayGpuInitCallback(OnGpuInit);
    Ov().prev_prepare = psx::SetOverlayGpuPrepareCallback(OnGpuPrepare);
    Ov().prev_render = psx::SetOverlayGpuRenderCallback(OnGpuRender);
    Ov().prev_frame = psx::SetOverlayFrameCallback(OnOverlayFrame);
    psx::SetHostEventListener(psx::HostEventPriority::Overlay, OnSdlEvent, m_state.get());
    Ov().prev_destroy = psx::SetOverlayDestroyCallback(OnGpuDestroy);
    ApplyOverlayRuntimeSettings();
}

void OverlayController::Close()
{
    if (!m_state || !m_state->installed)
    {
        return;
    }
    s_active_ov = m_state.get();
    FlushPendingSettingsSave(true, 0U);
    psx::SetHostEventListener(psx::HostEventPriority::Overlay, nullptr, nullptr);
    if (Ov().gpu_ready)
    {
        ReleaseSlotTextures();
        ImGui_ImplSDLGPU3_Shutdown();
        ImGui_ImplSDL3_Shutdown();
        ImGui::DestroyContext();
        Ov().gpu_ready = false;
    }
    Ov().installed = false;
    s_active_ov = nullptr;
}

bool OverlayController::IsPaused() const
{
    return m_state && m_state->installed &&
           (m_state->mode != OverlayMode::Hidden || m_state->focus_paused);
}

unsigned OverlayController::FastForwardSteps() const
{
    if (!m_state || !m_state->installed || !m_state->fast_forward_active ||
        m_state->cfg.settings == nullptr || IsPaused())
    {
        return 1U;
    }
    if (m_state->cfg.settings->fast_forward_speed == kUncappedFastForwardSpeed)
    {
        return kUncappedFastForwardSubsteps;
    }
    return std::clamp(m_state->cfg.settings->fast_forward_speed, kMinFastForwardSpeed,
                      kMaxFastForwardSpeed);
}

bool OverlayController::IsUncappedFastForward() const
{
    return m_state && m_state->installed && m_state->fast_forward_active &&
           m_state->cfg.settings != nullptr && !IsPaused() &&
           m_state->cfg.settings->fast_forward_speed == kUncappedFastForwardSpeed;
}

void OverlayController::StepPaused()
{
    if (!m_state || !m_state->installed)
    {
        return;
    }
    s_active_ov = m_state.get();
    const RouterOutput router =
        Ov().cfg.input != nullptr ? Ov().cfg.input->PollRouter() : RouterOutput{};
    HandleHotkeys(router);
    UpdateFastForwardAndRadial(router);
    if (Ov().pending_screenshot)
    {
        Ov().pending_screenshot = false;
        DoScreenshot();
    }
    if (OverlayIsPaused())
    {
        psx::PresentPausedFrame();
    }
}

void OverlayController::PollFastForward(const RouterOutput& router)
{
    if (!m_state || !m_state->installed)
    {
        return;
    }
    s_active_ov = m_state.get();
    UpdateFastForward(router);
}

void OverlayController::AfterVBlank(const RouterOutput& router, bool presented,
                                    const FrameSample& sample)
{
    if (!m_state || !m_state->installed)
    {
        return;
    }
    s_active_ov = m_state.get();
    m_state->last_game_pad = router.game_pad;
    HandleHotkeys(router);
    UpdateFastForwardAndRadial(router);
    if (Ov().pending_screenshot)
    {
        Ov().pending_screenshot = false;
        DoScreenshot();
    }
    if (presented)
    {
        if (Ov().cfg.metrics != nullptr)
        {
            Ov().cfg.metrics->PushSample(sample);
        }
        MaybeCaptureRewindSnapshot();
    }
}

void ApplyRuntimeSettings(const Settings& settings)
{
    constexpr std::array<int, 3> kLatencyTargetsMs = {25, 35, 50};
    const std::size_t lat_idx =
        static_cast<std::size_t>(std::clamp(settings.audio_latency_mode, 0, 2));
    psx::SetInternalResolution(settings.internal_res);
    psx::SetFullscreen(settings.fullscreen);
    psx::SetAspectMode(settings.aspect_mode);
    psx::SetPresentLinearFilter(settings.linear_filter);
    psx::SetPresentShader(settings.present_shader);
    psx::SetTexture3DFilter(settings.tex_3d_filter);
    psx::SetDitherMode(settings.dither_mode);
    psx::SetColor24Bit(settings.color_24bit);
    psx::SetFlashReduction(settings.flash_reduction);
    psx::SetVsyncMode(settings.vsync_mode);
    psx::SetDebugShowVram(settings.debug_vram);
    psx::SetAudioVolume(settings.volume);
    psx::SetAudioMusicVolume(settings.music_volume);
    psx::SetAudioSfxVolume(settings.sfx_volume);
    psx::SetAudioLatencyTargetMs(kLatencyTargetsMs[lat_idx]);
    psx::SetAudioMuted(settings.muted);
    psx::SetFastCdLoad(settings.fast_cd_load);
    SetGlyphStyleOverride(settings.glyph_style);
}

bool RunBootDiscPicker(const Game& game, std::string_view message, const DiscCheck& check)
{
    std::unique_ptr<OverlayController> owned;
    if (s_active_ov == nullptr)
    {
        psx::SetHeadlessMode(false);
        const std::string title(game.title);
        psx::SetWindowTitle(title.c_str());
        owned = std::make_unique<OverlayController>();
        OverlayConfig cfg{};
        cfg.game = &game;
        owned->Install(cfg);
    }
    auto reset_phase = core::MakeScopeExit([]() { Ov().boot_phase = BootPhase::Running; });
    Ov().boot_phase = BootPhase::Picker;
    Ov().boot.title = game.title;
    Ov().boot.subtitle = std::format("{} ({})", game.region, game.serial);
    Ov().boot.message =
        message.empty()
            ? std::format("Drop your {} ({}, {}) disc image or extracted folder onto this window.",
                          game.title, game.region, game.serial)
            : std::string(message);
    Ov().boot.log_path.clear();
    Ov().boot.check = &check;
    Ov().boot.accepted = false;
    Ov().boot.dismissed = false;

    while (!Ov().boot.accepted && !Ov().boot.dismissed && !psx::QuitRequested())
    {
        psx::PollHostEvents();
        std::filesystem::path candidate;
        {
            const std::scoped_lock lock(Ov().boot.dialog_mutex);
            candidate = std::exchange(Ov().boot.pending_path, {});
        }
        if (!candidate.empty() && check)
        {
            const std::string err = check(candidate);
            if (err.empty())
            {
                Ov().boot.accepted = true;
                break;
            }
            Ov().boot.message = err;
        }
        psx::PresentPausedFrame();
    }
    return Ov().boot.accepted;
}

void RunBootFatal(const Game& game, std::string_view sentence,
                  const std::filesystem::path& log_path)
{
    std::unique_ptr<OverlayController> owned;
    if (s_active_ov == nullptr)
    {
        psx::SetHeadlessMode(false);
        const std::string title(game.title);
        psx::SetWindowTitle(title.c_str());
        owned = std::make_unique<OverlayController>();
        OverlayConfig cfg{};
        cfg.game = &game;
        owned->Install(cfg);
    }
    auto reset_phase = core::MakeScopeExit([]() { Ov().boot_phase = BootPhase::Running; });
    Ov().boot_phase = BootPhase::Fatal;
    Ov().boot.title = std::format("{} cannot start", game.title);
    Ov().boot.subtitle = std::format("{} ({})", game.region, game.serial);
    Ov().boot.message = std::string(sentence);
    Ov().boot.log_path = log_path.string();
    Ov().boot.check = nullptr;
    Ov().boot.accepted = false;
    Ov().boot.dismissed = false;

    while (!Ov().boot.dismissed && !psx::QuitRequested())
    {
        psx::PollHostEvents();
        psx::PresentPausedFrame();
    }
}

namespace
{
constexpr std::string_view kSerialShape = "AAAA_000.00";
constexpr std::size_t kSerialLetters = 4U;
constexpr std::size_t kSerialMidDigits = 3U;
constexpr std::size_t kSerialTailOffset = 9U;
constexpr std::size_t kSerialTailDigits = 2U;

bool MatchesSerialShape(char shape, char c)
{
    const auto byte = static_cast<unsigned char>(c);
    if (shape == 'A')
    {
        return std::isupper(byte) != 0;
    }
    if (shape == '0')
    {
        return std::isdigit(byte) != 0;
    }
    return c == shape;
}

bool FitsSerial(std::string_view text, std::size_t at)
{
    if (at + kSerialShape.size() > text.size())
    {
        return false;
    }
    for (std::size_t i = 0U; i < kSerialShape.size(); ++i)
    {
        if (!MatchesSerialShape(kSerialShape[i], text[at + i]))
        {
            return false;
        }
    }
    return true;
}

bool WindowlessVideoDriver()
{
    const char* driver = std::getenv("SDL_VIDEO_DRIVER");
    return driver != nullptr &&
           (std::string_view(driver) == "offscreen" || std::string_view(driver) == "dummy");
}
}

std::optional<std::string> SerialInSystemCnf(std::string_view text)
{
    for (std::size_t at = 0U; at < text.size(); ++at)
    {
        if (FitsSerial(text, at))
        {
            return std::format("{}-{}{}", text.substr(at, kSerialLetters),
                               text.substr(at + kSerialLetters + 1U, kSerialMidDigits),
                               text.substr(at + kSerialTailOffset, kSerialTailDigits));
        }
    }
    return std::nullopt;
}

std::string WrongDiscSentence(const std::optional<std::string>& found, const Game& game,
                              std::string_view reason)
{
    if (!found)
    {
        return std::format("This is not a PlayStation disc. Drop your {} ({}, {}) "
                           "disc image or its extracted folder.",
                           game.title, game.region, game.serial);
    }
    if (*found != game.serial)
    {
        return std::format("This is {}, but this build plays {} ({}, {}). Drop "
                           "that disc instead.",
                           *found, game.title, game.region, game.serial);
    }
    return std::format("This disc is not the supported release ({}): {}. It may be damaged; make "
                       "the image again.",
                       game.serial, reason);
}

std::filesystem::path ExecutableDir()
{
    const char* base = SDL_GetBasePath();
    return base != nullptr ? std::filesystem::path(base) : std::filesystem::path{};
}

bool IsPortableMode()
{
    constexpr std::string_view kPortableMarker = "portable.txt";
    std::error_code ec;
    std::filesystem::path exe_dir = ExecutableDir();
    return !exe_dir.empty() && std::filesystem::exists(exe_dir / kPortableMarker, ec);
}

std::filesystem::path SettingsDir(std::string_view config_name)
{
    struct SdlFreeDeleter
    {
        void operator()(char* ptr) const noexcept { SDL_free(ptr); }
    };

    constexpr std::string_view kPortableMarker = "portable.txt";
    std::error_code ec;
    const std::string settings_file = std::format("{}.toml", config_name);
    std::filesystem::path exe_dir = ExecutableDir();
    if (!exe_dir.empty() && (std::filesystem::exists(exe_dir / kPortableMarker, ec) ||
                             std::filesystem::exists(exe_dir / settings_file, ec)))
    {
        return exe_dir;
    }
    const std::string pref_app = std::format("{}-port", config_name);
    const core::UniqueHandle<char, SdlFreeDeleter> pref(SDL_GetPrefPath("", pref_app.c_str()));
    return pref ? std::filesystem::path(pref.get()) : std::filesystem::path{};
}

bool AskForDisc(const Game& game, std::string_view message, const DiscCheck& check,
                [[maybe_unused]] const std::filesystem::path& settings_file,
                [[maybe_unused]] Settings* settings)
{
    if (WindowlessVideoDriver())
    {
        return false;
    }
    return RunBootDiscPicker(game, message, check);
}

void ShowFatal(const Game& game, std::string_view sentence)
{
    const auto log = core::Log::Path();
    if (!WindowlessVideoDriver())
    {
        RunBootFatal(game, sentence, log);
        return;
    }
    std::string text(sentence);
    if (!log.empty())
    {
        text += "\n\nDetails are in " + log.string();
    }
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, std::string(game.title).c_str(), text.c_str(),
                             nullptr);
}

}
