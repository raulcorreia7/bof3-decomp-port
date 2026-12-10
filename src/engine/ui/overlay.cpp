#include "engine/overlay.h"

#include "psx/audio.h"
#include "psx/cd.h"
#include "psx/disc.h"
#include "psx/vsync.h"

#if BOF3_FEATURE_REWIND
#include "core/rewind.h"
#endif
#include "core/sys_stats.h"
#include "engine/audio_out.h"
#include "engine/input.h"
#include "engine/keybindings.h"
#include "engine/metrics.h"
#include "engine/options.h"
#include "engine/settings_table.h"
#include "engine/ui/backend.h"
#include "engine/ui/canvas.h"
#include "engine/ui/console.h"
#include "engine/ui/internal.h"
#include "engine/ui/menu.h"
#include "engine/ui/prompts.h"
#include "engine/ui/theme.h"
#include "engine/ui/views.h"
#include "frontend/host.h"
#include "frontend/video_sdl3.h"
#include "machine/machine.h"
#include "machine/ui_skin.h"
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_gpu.h>
#include <SDL3/SDL_keyboard.h>
#include <SDL3/SDL_stdinc.h>
#include <SDL3/SDL_timer.h>
#include <SDL3/SDL_video.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace engine
{
namespace
{
constexpr float kGameWindowStepSpeedPerSec = 12.0F;
constexpr float kToastDurationSec = 2.55F;
constexpr std::size_t kMaxToasts = 3U;
constexpr unsigned kUncappedFastForwardSubsteps = 4U;
constexpr float kBytesPerMb = 1024.0F * 1024.0F;
constexpr std::size_t kMbBytes = std::size_t{1024U} * 1024U;
constexpr float kDefaultFrameDtSec = 1.0F / 60.0F;
constexpr float kMaxFrameDtSec = 0.1F;
constexpr float kNsToSec = 1.0e-9F;
constexpr std::uint64_t kSettingsDebounceNs = 300000000ULL;
constexpr std::uint64_t kMetricsRefreshNs = 250000000ULL;
constexpr float kIntroHoldSec = 0.25F;
constexpr float kIntroFadeSec = 0.40F;

OverlayState* s_active_ov = nullptr;

void SyncEffectiveFastCdLoad()
{
#if BOF3_FEATURE_FAST_CD_LOAD
    const OverlayState& ov = overlay_detail::Ov();
    if (ov.cfg.settings == nullptr)
    {
        return;
    }
    psx::SetFastCdLoad(ov.cfg.force_fast_cd_load || ov.cfg.settings->fast_cd_load);
#else
    psx::SetFastCdLoad(false);
#endif
}

void ApplyOverlayRuntimeSettings()
{
    const OverlayState& ov = overlay_detail::Ov();
    if (ov.cfg.settings == nullptr)
    {
        return;
    }
    ApplyRuntimeSettings(*ov.cfg.settings, ov.cfg.audio);
    overlay_detail::SyncEffectiveAudio();
    SyncEffectiveFastCdLoad();
    if (ov.cfg.on_settings_changed)
    {
        ov.cfg.on_settings_changed();
    }
}

void FlushPendingSettingsSave(bool force, std::uint64_t now_ns)
{
    OverlayState& ov = overlay_detail::Ov();
    if (!ov.settings_save_dirty || ov.cfg.settings == nullptr)
    {
        return;
    }
    if (!force && now_ns < ov.settings_save_deadline_ns)
    {
        return;
    }
    ov.settings_save_dirty = false;
    (void)SaveSettings(ov.cfg.settings_file, *ov.cfg.settings);
}

std::string_view CurrentActiveOverlayName()
{
    const OverlayState& ov = overlay_detail::Ov();
    if (ov.cfg.machine == nullptr)
    {
        return {};
    }
    const auto installed = ov.cfg.machine->Images().Installed();
    if (installed.empty() || installed.back()->name == nullptr)
    {
        return {};
    }
    return installed.back()->name;
}

// The HUD feature frees and recreates its tracker as the HUD mode changes, so never cache it.
MetricsTracker* LiveMetricsTracker()
{
    const OverlayState& ov = overlay_detail::Ov();
    return ov.cfg.metrics ? ov.cfg.metrics() : nullptr;
}

void RefreshMetricsTracker()
{
    OverlayState& ov = overlay_detail::Ov();
    MetricsTracker* tracker = LiveMetricsTracker();
    if (tracker == nullptr)
    {
        return;
    }
    tracker->SetInputPollUs(ov.metrics.gamepad_poll_us);
    tracker->SetActiveOverlay(CurrentActiveOverlayName());
    ov.metrics.summary = tracker->ComputeSummary();
}

bool IsMetricsOverlayVisible()
{
    const OverlayState& ov = overlay_detail::Ov();
    return ov.cfg.settings != nullptr && ov.cfg.settings->metrics_hud_mode > 0 &&
           ov.mode != OverlayMode::MainMenu && ov.mode != OverlayMode::Radial;
}

void UpdateWarnings(std::uint64_t now_ns)
{
    constexpr std::uint64_t kXrunHoldNs = 5000000000ULL;
    constexpr int kSpikesToWarn = 3;
    constexpr std::size_t kWindow = 120U;
    OverlayState& ov = overlay_detail::Ov();
    RuntimeMetrics& m = ov.metrics;
    const std::uint32_t xruns = m.audio.underruns + m.audio.overflows;
    if (xruns > ov.last_xruns)
    {
        ov.xrun_until_ns = now_ns + kXrunHoldNs;
    }
    ov.last_xruns = xruns;
    m.warn_audio = now_ns < ov.xrun_until_ns;
    const float spike_ms = m.TargetFrameMs() * kFrameSpikeFactor;
    int spikes = 0;
    if (m.tracker != nullptr)
    {
        const std::size_t n = m.tracker->Count();
        for (std::size_t i = n > kWindow ? n - kWindow : 0U; i < n; ++i)
        {
            spikes += m.tracker->SampleAt(i).total_ms > spike_ms ? 1 : 0;
        }
    }
    m.warn_frames = spikes >= kSpikesToWarn;
    constexpr float kRewindWarnThreshold = 0.98F;
    m.warn_rewind = ov.cfg.settings != nullptr && ov.cfg.settings->rewind_enabled &&
                    m.rewind_budget_mb > 0.0F &&
                    m.rewind_used_mb >= m.rewind_budget_mb * kRewindWarnThreshold;
}

void RefreshLiveMetrics(std::uint64_t now_ns)
{
    OverlayState& ov = overlay_detail::Ov();
    ov.metrics.tracker = LiveMetricsTracker();
    if (!IsMetricsOverlayVisible())
    {
        return;
    }
    if (ov.last_metrics_refresh_ns != 0U &&
        (now_ns - ov.last_metrics_refresh_ns) < kMetricsRefreshNs)
    {
        return;
    }
    ov.last_metrics_refresh_ns = now_ns;
    const frontend::VideoStats vs = frontend::GetVideoStats();
    const frontend::DisplayViewport vp = frontend::GetDisplayViewport();
    ov.metrics.audio = ov.cfg.audio != nullptr ? ov.cfg.audio->Stats() : psx::AudioStats{};
    ov.metrics.internal_res = vs.internal_res;
    ov.metrics.display_w = static_cast<std::uint32_t>(std::max(1, vp.disp_w));
    ov.metrics.display_h = static_cast<std::uint32_t>(std::max(1, vp.disp_h));
    ov.metrics.gpu_batches = vs.gpu_batches;
    ov.metrics.gpu_triangles = vs.gpu_triangles;
    ov.metrics.gpu_hazard_flushes = vs.gpu_hazard_flushes;
    ov.metrics.driver_vsync = vs.driver_vsync;
    ov.metrics.is_pal = psx::IsPalVideoMode();
    const core::ProcessSystemStats sys = core::SampleProcessSystemStats();
    ov.metrics.ram_used_mb = static_cast<float>(sys.rss_bytes) / kBytesPerMb;
    ov.metrics.vram_used_mb = static_cast<float>(vs.vram_used_bytes) / kBytesPerMb;
    ov.metrics.process_cpu_pct = sys.cpu_usage_pct;
    ov.metrics.cd_cache_hit_pct =
        ov.cfg.disc != nullptr ? static_cast<float>(ov.cfg.disc->CacheStats().HitRatePct()) : 0.0F;
    ov.metrics.input_gamepad = ov.last_input_gamepad;
    ov.metrics.connected_gamepads =
        ov.cfg.input != nullptr ? ov.cfg.input->ConnectedGamepadCount() : 0;
    ov.metrics.gamepad_poll_us = ov.cfg.input != nullptr ? ov.cfg.input->LastGamepadPollUs() : 0.0F;
    RefreshMetricsTracker();
#if BOF3_FEATURE_REWIND
    const core::RewindBuffer* rewind = overlay_detail::ActiveRewind();
    ov.metrics.rewind_used_mb =
        rewind != nullptr ? static_cast<float>(rewind->MemoryBytes()) / kBytesPerMb : 0.0F;
    ov.metrics.rewind_frames = overlay_detail::RewindFrameCount();
    ov.metrics.rewind_seconds = overlay_detail::RewindBufferedSeconds();
#endif
    UpdateWarnings(now_ns);
}

void InitWindowSize(SDL_Window* window, OverlayState& ov)
{
    if (ov.cfg.settings != nullptr && ov.cfg.settings->window_width > 0U &&
        ov.cfg.settings->window_height > 0U && !frontend::IsFullscreen())
    {
        SDL_SetWindowSize(window, static_cast<int>(ov.cfg.settings->window_width),
                          static_cast<int>(ov.cfg.settings->window_height));
    }
}

bool NeedsOverlayUi(const OverlayState& ov) noexcept
{
    if (ov.boot_phase != BootPhase::Running || ov.mode != OverlayMode::Hidden ||
        !ov.cfg.initial_surface.empty() || !ov.toasts.empty() || ov.intro_fade_active ||
        ov.fast_forward_active)
    {
        return true;
    }
    const Settings* st = ov.cfg.settings;
    return st != nullptr && (st->metrics_hud_mode > 0 || st->input_display || st->flash_reduction);
}

bool EnsureOverlayBackend(OverlayState& ov)
{
    if (ov.gpu_ready)
    {
        return true;
    }
    if (ov.device == nullptr)
    {
        return false;
    }
    ov.backend = std::make_unique<ui::Backend>();
    ov.active_backend = ov.backend.get();
    if (ov.backend && ov.backend->InitGpu(ov.window, ov.device, ov.target_format))
    {
        ov.gpu_ready = true;
        overlay_detail::RefreshSlotSummaries();
        return true;
    }
    ov.backend.reset();
    ov.active_backend = nullptr;
    return false;
}

void OnGpuInit(SDL_Window* window, SDL_GPUDevice* device)
{
    if (s_active_ov == nullptr || device == nullptr)
    {
        return;
    }
    OverlayState& ov = overlay_detail::Ov();
    SDL_GPUTextureFormat target_format = window != nullptr
                                             ? SDL_GetGPUSwapchainTextureFormat(device, window)
                                             : SDL_GPU_TEXTUREFORMAT_INVALID;
    if (target_format == SDL_GPU_TEXTUREFORMAT_INVALID)
    {
        target_format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    }
    ov.window = window;
    ov.device = device;
    ov.target_format = target_format;
    if (window != nullptr)
    {
        InitWindowSize(window, ov);
    }
    ApplyOverlayRuntimeSettings();
}

void HandleWindowFocusOrScale(const SDL_Event& event)
{
    OverlayState& ov = overlay_detail::Ov();
    if (event.type == SDL_EVENT_WINDOW_FOCUS_LOST)
    {
        ov.window_focused = false;
        ov.focus_paused = ov.cfg.settings != nullptr && ov.cfg.settings->pause_on_focus_loss;
        overlay_detail::SyncEffectiveAudio();
    }
    else if (event.type == SDL_EVENT_WINDOW_FOCUS_GAINED)
    {
        ov.window_focused = true;
        ov.focus_paused = false;
        overlay_detail::SyncEffectiveAudio();
    }
    else if (event.type == SDL_EVENT_WINDOW_RESIZED && ov.cfg.settings != nullptr &&
             !frontend::IsFullscreen() && event.window.data1 > 0 && event.window.data2 > 0)
    {
        ov.cfg.settings->window_width = static_cast<unsigned>(event.window.data1);
        ov.cfg.settings->window_height = static_cast<unsigned>(event.window.data2);
        overlay_detail::SaveCurrentSettings();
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
    OverlayState& ov = overlay_detail::Ov();
    if (type == SDL_EVENT_GAMEPAD_BUTTON_DOWN || type == SDL_EVENT_GAMEPAD_AXIS_MOTION)
    {
        ov.last_input_gamepad = true;
    }
    else if (type == SDL_EVENT_KEY_DOWN || type == SDL_EVENT_MOUSE_BUTTON_DOWN)
    {
        ov.last_input_gamepad = false;
    }
}

bool HandleConsoleToggleKey(const SDL_Event& event, OverlayState& ov)
{
    if (event.type != SDL_EVENT_KEY_DOWN || event.key.repeat || event.key.key != SDLK_GRAVE ||
        ov.cfg.settings == nullptr || !ov.cfg.settings->developer_mode)
    {
        return false;
    }
    if (ov.mode == OverlayMode::Console)
    {
        overlay_detail::CloseAllMenus();
    }
    else if (ov.mode == OverlayMode::Hidden || ov.mode == OverlayMode::MainMenu)
    {
        overlay_detail::OpenConsole();
    }
    return true;
}

void OnSDLEvent(const SDL_Event& event)
{
    if (s_active_ov == nullptr)
    {
        return;
    }
    OverlayState& ov = overlay_detail::Ov();
    HandleWindowFocusOrScale(event);
    UpdateLastInputDevice(event.type);
    if (ov.boot_phase != BootPhase::Running)
    {
        overlay_detail::HandleBootSDLEvent(event);
        return;
    }
    if (ov.rebind.active)
    {
        if (ov.rebind.HandleSDLEvent(event, ov.bindings))
        {
            overlay_detail::SaveCurrentKeybindings();
            overlay_detail::PushToast("Binding updated", theme::kAccent);
        }
        return;
    }
    if (HandleConsoleToggleKey(event, ov) || event.type == SDL_EVENT_GAMEPAD_ADDED ||
        event.type == SDL_EVENT_GAMEPAD_REMOVED)
    {
        return;
    }
    if (ov.gpu_ready && ov.active_backend != nullptr &&
        (!IsInteractiveInputEvent(event.type) || overlay_detail::IsInteractiveMode(ov.mode)))
    {
        ov.active_backend->ProcessEvent(event);
    }
}

void TickTimersAndToasts(float dt_sec)
{
    OverlayState& ov = overlay_detail::Ov();
    ov.ui_anim_sec += dt_sec;
    const float target_alpha = (ov.mode == OverlayMode::MainMenu) ? 1.0F : 0.0F;
    const float step = kGameWindowStepSpeedPerSec * dt_sec;
    if (ov.menu_alpha < target_alpha)
    {
        ov.menu_alpha = std::min(target_alpha, ov.menu_alpha + step);
    }
    else if (ov.menu_alpha > target_alpha)
    {
        ov.menu_alpha = std::max(target_alpha, ov.menu_alpha - step);
    }
    if (ov.intro_fade_active)
    {
        ov.intro_fade_elapsed_sec += dt_sec;
        if (ov.intro_fade_elapsed_sec >= kIntroHoldSec + kIntroFadeSec)
        {
            ov.intro_fade_active = false;
        }
    }
    for (OsdToast& toast : ov.toasts)
    {
        toast.remaining_sec -= dt_sec;
    }
    std::erase_if(ov.toasts, [](const OsdToast& t) { return t.remaining_sec <= 0.0F; });
    overlay_detail::TickSkinIdleEviction(dt_sec);
}

void DrawIntroFade()
{
    const OverlayState& ov = overlay_detail::Ov();
    if (!ov.intro_fade_active || ov.active_backend == nullptr)
    {
        return;
    }
    float alpha = 1.0F;
    if (ov.intro_fade_elapsed_sec > kIntroHoldSec)
    {
        const float t =
            std::clamp((ov.intro_fade_elapsed_sec - kIntroHoldSec) / kIntroFadeSec, 0.0F, 1.0F);
        alpha = (1.0F - t) * (1.0F - t);
    }
    const ui::Canvas c(ov.active_backend, overlay_detail::CurrentFrame());
    c.Fill(c.Frame().Window(), ui::Color(ui::Color4(0.0F, 0.0F, 0.0F, alpha)));
}

HudScene BuildHudScene(const OverlayState& ov, const Settings* st, RewindBarViewData* rewind,
                       const theme::UiTheme* ui_theme)
{
    constexpr int kDefaultOpacity = 60;
    HudScene scene;
    scene.metrics = &ov.metrics;
    scene.level = st != nullptr ? st->metrics_hud_mode : 0;
    scene.opacity = st != nullptr ? st->hud_opacity : kDefaultOpacity;
    scene.corner = st != nullptr ? st->hud_corner : 0;
    scene.fast_forward = ov.fast_forward_active;
    scene.ff_speed = st != nullptr ? st->fast_forward_speed : 0U;
    scene.banner = ov.mode == OverlayMode::QuickPause;
    scene.input_display = st != nullptr && st->input_display;
    scene.pad_mask = ov.last_game_pad;
    scene.toasts = ov.toasts;
    scene.rewind = rewind;
    scene.device = overlay_detail::ActiveDevice();
    scene.bindings = &ov.bindings;
    scene.ui_theme = ui_theme;
    return scene;
}

void DrawFlashDamp(const OverlayState& ov, const ui::UiFrame& frame, const Settings* st)
{
    if (st == nullptr || !st->flash_reduction)
    {
        return;
    }
    const float flash_damp = frontend::GetFlashDampAlpha();
    if (flash_damp <= 0.0F)
    {
        return;
    }
    constexpr float kFlashDampScale = 0.55F;
    const frontend::DisplayViewport vp = frontend::GetDisplayViewport();
    const ui::Canvas bg(ov.active_backend, frame, nullptr, ui::Layer::Background);
    bg.Fill(ui::Rect{static_cast<float>(vp.x), static_cast<float>(vp.y),
                     static_cast<float>(vp.x + vp.w), static_cast<float>(vp.y + vp.h)},
            ui::Color(ui::Color4(0.0F, 0.0F, 0.0F,
                                 std::clamp(flash_damp * kFlashDampScale, 0.0F, 1.0F))));
}

void DrawGameOverlays()
{
    OverlayState& ov = overlay_detail::Ov();
    if (ov.active_backend == nullptr)
    {
        return;
    }
    const ui::UiFrame frame = overlay_detail::CurrentFrame();
    const Settings* st = ov.cfg.settings;
    DrawFlashDamp(ov, frame, st);
    DrawIntroFade();
    const bool covered = ov.mode == OverlayMode::MainMenu || ov.mode == OverlayMode::Radial ||
                         ov.mode == OverlayMode::Console;
    const bool in_rewind = ov.mode == OverlayMode::RewindBar;
    const bool has_hud = (st != nullptr && (st->metrics_hud_mode > 0 || st->input_display)) ||
                         ov.mode == OverlayMode::QuickPause || in_rewind || !ov.toasts.empty();
    if (covered || !has_hud)
    {
        return;
    }
    overlay_detail::EnsureSkinAtlasLoaded();
    const theme::UiTheme ui_theme = overlay_detail::ActiveTheme();
    RewindBarViewData rewind = in_rewind ? overlay_detail::RewindView() : RewindBarViewData{};
    const HudScene scene = BuildHudScene(ov, st, in_rewind ? &rewind : nullptr, &ui_theme);
    const ui::Canvas canvas(ov.active_backend, frame);
    DrawHudScene(canvas, scene);
    if (in_rewind)
    {
        overlay_detail::ApplyRewindView(rewind);
    }
}

int ForcedCaptureMenuTab(std::string_view surface)
{
    struct TabName
    {
        std::string_view name;
        OverlayTab tab;
    };

    static constexpr std::array<TabName, 4> kTabs = {{
        {"display", OverlayTab::Display},
        {"sound", OverlayTab::Sound},
        {"controls", OverlayTab::Controls},
        {"developer", OverlayTab::Developer},
    }};
    for (const TabName& entry : kTabs)
    {
        if (surface == entry.name)
        {
            return static_cast<int>(entry.tab);
        }
    }
    return static_cast<int>(OverlayTab::Game);
}

std::vector<DynamicChoice> AudioDeviceDynamicChoices()
{
    std::vector<DynamicChoice> out;
    out.push_back({"", "Default"});
    for (std::string& name : AudioOut::PlaybackDevices())
    {
        out.push_back({name, name});
    }
    return out;
}

std::vector<DynamicChoice> RadialCommandDynamicChoices()
{
    std::vector<DynamicChoice> out;
    for (const overlay_detail::OverlayCommandInfo& info : overlay_detail::OverlayCommandCatalog())
    {
        if (info.radial_assignable)
        {
            out.push_back({std::string(info.name), std::string(info.label)});
        }
    }
    return out;
}

void RegisterOverlayDynamicChoices()
{
    RegisterDynamicChoices("audio.device", &AudioDeviceDynamicChoices);
    constexpr std::array<std::string_view, 6> kRadialIds = {
        "radial.slot_1", "radial.slot_2", "radial.slot_3",
        "radial.slot_4", "radial.slot_5", "radial.slot_6",
    };
    for (const std::string_view id : kRadialIds)
    {
        RegisterDynamicChoices(id, &RadialCommandDynamicChoices);
    }
}

void ConfigureForcedMenuCapture(OverlayState& ov, std::string_view s)
{
    ov.menu_alpha = 1.0F;
    ov.menu.sub_view = ui::SubViewKind::None;
    if (s == "saves")
    {
        ov.menu.sub_view = ui::SubViewKind::SaveStates;
    }
    else if (s == "boosters")
    {
        ov.menu.sub_view = ui::SubViewKind::Boosters;
    }
    else if (s == "memcards")
    {
        ov.menu.sub_view = ui::SubViewKind::MemoryCards;
    }
    else if (s == "radial_slots")
    {
        ov.menu.sub_view = ui::SubViewKind::RadialSlots;
    }
    const bool adv = s == "display_adv" || s == "sound_adv";
    std::string_view tab_name = s;
    if (s == "display_adv")
    {
        tab_name = "display";
    }
    else if (s == "sound_adv")
    {
        tab_name = "sound";
    }
    ov.menu.tab = ForcedCaptureMenuTab(tab_name);
    ov.menu.advanced_open.fill(false);
    if (adv)
    {
        ov.menu.advanced_open[static_cast<std::size_t>(ov.menu.tab)] = true;
    }
}

void DrawForcedCaptureSurface(OverlayState& ov)
{
    const std::string_view s = ov.cfg.initial_surface;
    if (s == "boot")
    {
        overlay_detail::DrawBootCardFrame(
            "Breath of Fire III", "USA (SLUS-00422)",
            "Select your Breath of Fire III (USA, SLUS-00422) disc image (.cue/.bin/.iso) or "
            "extracted folder to begin.\nChoose a file below, drag and drop it onto this window, "
            "or enter a path.",
            false);
        return;
    }
    if (s == "radial")
    {
        ov.radial.hovered = 0;
        overlay_detail::DrawRadialMode();
        return;
    }
    if (s == "console")
    {
        overlay_detail::EnsureSkinAtlasLoaded();
        if (ov.console.output.empty())
        {
            ui::ExecuteConsoleCommand(ov.console, "status", ov);
        }
        const ui::Canvas c(ov.active_backend, overlay_detail::CurrentFrame());
        ui::DrawConsole(c, ov.console, overlay_detail::ActiveDevice(), ov.bindings,
                        overlay_detail::ActiveTheme());
        return;
    }
    if (s == "toast")
    {
        if (ov.toasts.empty())
        {
            overlay_detail::PushToast("Saved State — Slot 1", overlay_detail::ActiveTheme().accent);
            constexpr float kToastMidLifeFrac = 0.5F;
            ov.toasts.back().remaining_sec = ov.toasts.back().total_sec * kToastMidLifeFrac;
        }
        DrawGameOverlays();
        return;
    }
    ConfigureForcedMenuCapture(ov, s);
    overlay_detail::DrawMainMenuShell();
}

void DrawActiveOverlayLayers()
{
    OverlayState& ov = overlay_detail::Ov();
    if (ov.boot_phase != BootPhase::Running)
    {
        overlay_detail::DrawBootCardFrame(ov.boot.title, ov.boot.subtitle, ov.boot.message,
                                          ov.boot_phase == BootPhase::Fatal);
        return;
    }
    if (!ov.cfg.initial_surface.empty())
    {
        DrawForcedCaptureSurface(ov);
        return;
    }
    overlay_detail::DrawMainMenuShell();
    if (ov.mode == OverlayMode::Radial)
    {
        overlay_detail::DrawRadialMode();
    }
    if (ov.mode == OverlayMode::Console)
    {
        overlay_detail::DrawConsoleMode();
    }
    DrawGameOverlays();
}

ui::NavMask SampleHeldNav()
{
    const OverlayState& ov = overlay_detail::Ov();
    int count = 0;
    const bool* keys = SDL_GetKeyboardState(&count);
    constexpr float kNavDeadzoneMin = 0.3F;
    constexpr float kNavDeadzoneMax = 0.9F;
    return ui::SampleNav(
        overlay_detail::ActivePadState(), keys, count,
        std::clamp(ov.bindings.sticks.left_deadzone, kNavDeadzoneMin, kNavDeadzoneMax));
}

void UpdateNav(float dt)
{
    OverlayState& ov = overlay_detail::Ov();
    ov.nav_fired = 0;
    if (ov.cfg.input != nullptr)
    {
        switch (ov.cfg.input->ActivePadKind())
        {
        case PadKind::PlayStation:
            ov.pad_device = ui::Device::PlayStation;
            break;
        case PadKind::Switch:
            ov.pad_device = ui::Device::Switch;
            break;
        default:
            ov.pad_device = ui::Device::Xbox;
            break;
        }
    }
    if (!overlay_detail::IsInteractiveMode(ov.mode) && ov.boot_phase == BootPhase::Running)
    {
        return;
    }
    const ui::NavMask held = SampleHeldNav();
    if (ov.rebind.active)
    {
        ov.nav.Rearm(held);
        return;
    }
    ov.nav_fired = ov.nav.Update(held, dt);
}

void OnOverlayFrame()
{
    if (s_active_ov == nullptr)
    {
        return;
    }
    OverlayState& ov = overlay_detail::Ov();
    if (ov.device == nullptr)
    {
        return;
    }
    const std::uint64_t now_ns = SDL_GetTicksNS();
    const float dt = ov.last_tick_ns == 0U
                         ? kDefaultFrameDtSec
                         : std::clamp(static_cast<float>(now_ns - ov.last_tick_ns) * kNsToSec, 0.0F,
                                      kMaxFrameDtSec);
    ov.last_tick_ns = now_ns;
    TickTimersAndToasts(dt);
    FlushPendingSettingsSave(false, now_ns);
    RefreshLiveMetrics(now_ns);

    const PadDeviceState pad = overlay_detail::ActivePadState();
    if (ov.rebind.active && ov.rebind.PollGamepadCapture(pad, ov.bindings))
    {
        overlay_detail::SaveCurrentKeybindings();
        overlay_detail::PushToast("Gamepad binding updated", theme::kAccent);
    }

    if (!ov.gpu_ready && (!NeedsOverlayUi(ov) || !EnsureOverlayBackend(ov)))
    {
        return;
    }
    if (ov.active_backend == nullptr)
    {
        return;
    }
    UpdateNav(dt);
    ov.active_backend->BeginFrame({});
    DrawActiveOverlayLayers();
    ov.active_backend->EndFrame();
}

auto* ReadyGpuBackend()
{
    if (s_active_ov == nullptr)
    {
        return static_cast<decltype(overlay_detail::Ov().active_backend)>(nullptr);
    }
    const OverlayState& ov = overlay_detail::Ov();
    return ov.gpu_ready ? ov.active_backend : nullptr;
}

void OnGpuPrepare(SDL_GPUCommandBuffer* cmd)
{
    if (auto* backend = ReadyGpuBackend())
    {
        overlay_detail::UploadDirtyThumbnails(cmd);
        backend->PrepareGpu(cmd);
    }
}

void OnGpuRender(SDL_GPUCommandBuffer* cmd, SDL_GPURenderPass* pass)
{
    if (auto* backend = ReadyGpuBackend())
    {
        backend->RenderGpu(cmd, pass);
    }
}

void OnGpuDestroy()
{
    if (s_active_ov == nullptr)
    {
        return;
    }
    OverlayState& ov = overlay_detail::Ov();
    if (ov.gpu_ready)
    {
        ov.skin_atlas.Release(ov.active_backend);
        overlay_detail::ReleaseSlotTextures();
        if (ov.backend)
        {
            ov.backend->Shutdown();
            ov.backend.reset();
        }
        ov.active_backend = nullptr;
        ov.gpu_ready = false;
    }
    ov.window = nullptr;
    ov.device = nullptr;
}

class COverlayBridge final : public frontend::IOverlayHooks, public frontend::IEventListener
{
public:
    void OnInit(SDL_Window* window, SDL_GPUDevice* device) override { OnGpuInit(window, device); }

    void OnPrepare(SDL_GPUCommandBuffer* cmd) override { OnGpuPrepare(cmd); }

    void OnRender(SDL_GPUCommandBuffer* cmd, SDL_GPURenderPass* pass) override
    {
        OnGpuRender(cmd, pass);
    }

    void OnFrame() override { OnOverlayFrame(); }

    void OnDestroy() override { OnGpuDestroy(); }

    void OnEvent(const SDL_Event& event) override { OnSDLEvent(event); }
};

COverlayBridge s_overlay_bridge;

}

namespace overlay_detail
{

OverlayState* ActiveOverlay() noexcept
{
    return s_active_ov;
}

OverlayState& Ov() noexcept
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
           mode == OverlayMode::Radial || mode == OverlayMode::Console;
}

const std::filesystem::path& OverlayDataDir()
{
    const OverlayState& ov = Ov();
    return !ov.cfg.data_dir.empty() ? ov.cfg.data_dir : ov.cfg.save_dir;
}

PadDeviceState ActivePadState()
{
    const OverlayState& ov = Ov();
    return ov.cfg.input != nullptr ? ov.cfg.input->GamepadState() : PadDeviceState{};
}

void PushToast(std::string text, ui::Color4 accent)
{
    OverlayState& ov = Ov();
    ov.toasts.push_back(OsdToast{
        .text = std::move(text),
        .accent = accent,
        .remaining_sec = kToastDurationSec,
        .total_sec = kToastDurationSec,
    });
    if (ov.toasts.size() > kMaxToasts)
    {
        ov.toasts.erase(ov.toasts.begin());
    }
}

void SyncEffectiveAudio()
{
    const OverlayState& ov = Ov();
    if (ov.cfg.settings == nullptr)
    {
        return;
    }
    const Settings& st = *ov.cfg.settings;
    const bool ff_mute = ov.fast_forward_active && st.mute_fast_forward;
    const bool focus_mute = !ov.window_focused && st.mute_on_focus_loss;
    if (ov.cfg.audio != nullptr)
    {
        ov.cfg.audio->SetVolume(st.volume);
        ov.cfg.audio->SetMuted(st.muted || ff_mute || focus_mute);
        ov.cfg.audio->SetPaused(OverlayIsPaused());
    }
}

void SyncEffectiveVsync()
{
    const OverlayState& ov = Ov();
    if (ov.cfg.settings == nullptr)
    {
        return;
    }
    const bool uncapped_ff =
        ov.fast_forward_active && ov.cfg.settings->fast_forward_speed == kUncappedFastForwardSpeed;
    frontend::SetVsyncMode(uncapped_ff ? frontend::kVsyncLimitless : ov.cfg.settings->vsync_mode);
}

void SaveCurrentSettings()
{
    OverlayState& ov = Ov();
    if (ov.cfg.settings == nullptr)
    {
        return;
    }
    ApplyOverlayRuntimeSettings();
    SyncEffectiveVsync();
#if BOF3_FEATURE_REWIND
    if (!ov.cfg.settings->rewind_enabled)
    {
        ov.rewind_has_cancel = false;
        std::vector<std::uint8_t>().swap(ov.rewind_cancel_snap);
    }
#endif
    ov.settings_save_dirty = true;
    ov.settings_save_deadline_ns = SDL_GetTicksNS() + kSettingsDebounceNs;
}

void SaveCurrentKeybindings()
{
    OverlayState& ov = Ov();
    if (ov.cfg.input != nullptr)
    {
        ov.cfg.input->ApplyBindings(ov.bindings);
    }
    (void)SaveKeybindingsFile(ov.cfg.settings_file, ov.bindings);
}

void SetMode(OverlayMode next)
{
    OverlayState& ov = Ov();
    const OverlayMode prev = ov.mode;
    ov.mode = next;
    ov.radial.open = (next == OverlayMode::Radial);
    if (next == OverlayMode::Radial)
    {
        ov.radial.origin_set = false;
        ov.radial.hovered = -1;
    }
    if (next != OverlayMode::Console && ov.active_backend != nullptr)
    {
        ov.active_backend->SetTextInputActive(false);
    }
    if (next != OverlayMode::MainMenu)
    {
        ov.rebind.Cancel();
        ov.menu.ResetTransientOnClose();
    }
    ov.nav.Rearm(SampleHeldNav());
    if (ov.cfg.input != nullptr)
    {
        ov.cfg.input->SetLayer(IsInteractiveMode(next) ? InputLayer::Overlay : InputLayer::Game);
    }
    SyncEffectiveAudio();
    if (prev == OverlayMode::Hidden && next != OverlayMode::Hidden)
    {
        EnsureSkinAtlasLoaded();
        PlayUiSfx(machine::SkinSfxId::Open);
    }
    else if (prev != OverlayMode::Hidden && next == OverlayMode::Hidden)
    {
        PlayUiSfx(machine::SkinSfxId::Cancel);
    }
}

void OpenMenuOnTab(OverlayTab tab)
{
    OverlayState& ov = Ov();
    EnsureSkinAtlasLoaded();
    ov.menu.ResetTransientOnClose();
    ov.menu.tab = static_cast<int>(tab);
    ov.menu.focus[static_cast<std::size_t>(OverlayTab::Game)] = 0;
    if (ov.cfg.input != nullptr)
    {
        ov.bindings = ov.cfg.input->CurrentBindings();
    }
    RefreshSlotSummaries();
    SetMode(OverlayMode::MainMenu);
}

void CloseAllMenus()
{
    SetMode(OverlayMode::Hidden);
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
    OverlayState& ov = overlay_detail::Ov();
    ov.cfg = config;
    ov.installed = true;
    ov.mode = OverlayMode::Hidden;
    ov.menu = ui::MenuState{};
    ov.menu.focus.fill(0);
    ov.active_slot = 1;
    ov.menu_alpha = 0.0F;
    ov.ui_anim_sec = 0.0F;
    ov.skin_idle_sec = 0.0F;
    ov.intro_fade_elapsed_sec = 0.0F;
    ov.intro_fade_active =
        !config.offscreen && config.settings != nullptr && config.settings->intro_fade;
    ov.fast_forward_toggled = false;
    ov.fast_forward_active = false;
    ov.bindings = config.input != nullptr ? config.input->CurrentBindings() : DefaultKeybindings();
#if BOF3_FEATURE_REWIND
    ov.metrics.rewind_budget_mb =
        static_cast<float>(core::kDefaultRewindBytes) / static_cast<float>(kMbBytes);
#endif
    ov.metrics.tracker = LiveMetricsTracker();

    RegisterOverlayDynamicChoices();
    frontend::SetOverlayHooks(&s_overlay_bridge);
    frontend::SetHostEventListener(frontend::HostEventPriority::Overlay, &s_overlay_bridge);
    ApplyOverlayRuntimeSettings();
}

void OverlayController::Close()
{
    if (!m_state || !m_state->installed)
    {
        return;
    }
    s_active_ov = m_state.get();
    OverlayState& ov = overlay_detail::Ov();
    FlushPendingSettingsSave(true, 0U);
    frontend::SetOverlayHooks(nullptr);
    frontend::SetHostEventListener(frontend::HostEventPriority::Overlay, nullptr);
    if (ov.gpu_ready)
    {
        ov.skin_atlas.Release(ov.active_backend);
        overlay_detail::ReleaseSlotTextures();
        if (ov.backend)
        {
            ov.backend->Shutdown();
            ov.backend.reset();
        }
        ov.active_backend = nullptr;
        ov.gpu_ready = false;
    }
#if BOF3_FEATURE_REWIND
    ov.rewind_has_cancel = false;
    std::vector<std::uint8_t>().swap(ov.rewind_cancel_snap);
#endif
    ov.installed = false;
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
    m_state->ff_polled_this_tick = false;
    s_active_ov = m_state.get();
    OverlayState& ov = overlay_detail::Ov();
    const RouterOutput router =
        ov.cfg.input != nullptr ? ov.cfg.input->PollRouter() : RouterOutput{};
    overlay_detail::HandleHotkeys(router);
    overlay_detail::UpdateFastForwardAndRadial(router);
    if (ov.pending_screenshot)
    {
        ov.pending_screenshot = false;
        overlay_detail::DoScreenshot();
    }
    if (overlay_detail::OverlayIsPaused())
    {
        frontend::PresentPausedFrame();
    }
}

void OverlayController::PollFastForward(const RouterOutput& router)
{
    if (!m_state || !m_state->installed)
    {
        return;
    }
    s_active_ov = m_state.get();
    overlay_detail::UpdateFastForward(router);
    m_state->ff_polled_this_tick = true;
}

void OverlayController::AfterVBlank(const RouterOutput& router, bool presented,
                                    const FrameSample& sample)
{
    if (!m_state || !m_state->installed)
    {
        return;
    }
    s_active_ov = m_state.get();
    OverlayState& ov = overlay_detail::Ov();
    m_state->last_game_pad = router.game_pad;
    overlay_detail::HandleHotkeys(router);
    if (m_state->ff_polled_this_tick)
    {
        m_state->ff_polled_this_tick = false;
        overlay_detail::UpdateRadial(router);
    }
    else
    {
        overlay_detail::UpdateFastForwardAndRadial(router);
    }
    if (ov.pending_screenshot)
    {
        ov.pending_screenshot = false;
        overlay_detail::DoScreenshot();
    }
    // Every host tick ends in a present, so every tick is a display frame; gating on the game's
    // own present dropped headless ticks and with them their wall time.
    if (MetricsTracker* tracker = LiveMetricsTracker(); tracker != nullptr)
    {
        tracker->PushSample(sample);
    }
    if (presented)
    {
        overlay_detail::MaybeCaptureRewindSnapshot();
    }
}

namespace
{
void ApplyRuntimeVideoSettings(const Settings& settings)
{
#if BOF3_FEATURE_VIDEO_FILTERS
    frontend::SetInternalResolution(settings.internal_res);
    frontend::SetPresentLinearFilter(settings.linear_filter);
    frontend::SetOutputFilter(settings.present_shader);
    frontend::SetPostFilter(settings.post_filter);
    frontend::SetTextureFilter(settings.tex_3d_filter);
    frontend::SetDitherMode(settings.dither_mode);
    frontend::SetColor24Bit(settings.color_24bit);
#else
    frontend::SetInternalResolution(1U);
    frontend::SetPresentLinearFilter(false);
    frontend::SetOutputFilter(static_cast<int>(frontend::OutputFilter::Nearest));
    frontend::SetPostFilter(static_cast<int>(frontend::PostFilter::None));
    frontend::SetTextureFilter(static_cast<int>(frontend::TextureFilter::Nearest));
    frontend::SetDitherMode(0);
    frontend::SetColor24Bit(false);
#endif
#if BOF3_FEATURE_WIDESCREEN
    frontend::SetAspectMode(settings.aspect_mode);
#else
    frontend::SetAspectMode(static_cast<int>(frontend::AspectMode::ConsolePar));
    frontend::SetWidescreenExtraCols(0);
#endif
#if BOF3_FEATURE_TEXTURE_SCALE
    frontend::SetTextureScale(settings.texture_scale);
#else
    frontend::SetTextureScale(0);
#endif
    frontend::SetFullscreen(settings.fullscreen);
    frontend::SetFlashReduction(settings.flash_reduction);
    frontend::SetVsyncMode(settings.vsync_mode);
    frontend::SetDebugShowVram(settings.debug_vram);
}
}

void ApplyRuntimeSettings(const Settings& settings, AudioOut* audio)
{
    constexpr std::array<int, 3> kLatencyTargetsMs = {25, 35, 50};
    const std::size_t lat_idx =
        static_cast<std::size_t>(std::clamp(settings.audio_latency_mode, 0, 2));
    ApplyRuntimeVideoSettings(settings);
#if BOF3_FEATURE_FAST_CD_LOAD
    psx::SetFastCdLoad(settings.fast_cd_load);
#else
    psx::SetFastCdLoad(false);
#endif
    psx::SetAudioMusicVolume(settings.music_volume);
    psx::SetAudioSfxVolume(settings.sfx_volume);
    if (audio != nullptr)
    {
        audio->SetVolume(settings.volume);
        audio->SetLatencyTargetMs(kLatencyTargetsMs[lat_idx]);
        audio->SetMuted(settings.muted);
#if !BOF3_FEATURE_AUDIO_FILTERS
        audio->SetLowPassEnabled(false);
        audio->SetDeviceName(settings.audio_device);
#endif
    }
}

}
