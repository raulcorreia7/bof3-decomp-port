#include "engine/overlay.h"

#include "psx/audio.h"
#include "psx/cd.h"
#include "psx/disc.h"
#include "psx/vsync.h"

#if BOF3_FEATURE_REWIND
#include "core/rewind.h"
#endif
#include "core/math.h"
#include "core/sys_stats.h"
#include "engine/audio_out.h"
#include "engine/features.h"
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
#if BOF3_FEATURE_REWIND
constexpr std::size_t kMbBytes = std::size_t{1024U} * 1024U;
#endif
constexpr float kDefaultFrameDtSec = 1.0F / 60.0F;
constexpr float kMaxFrameDtSec = 0.1F;
constexpr float kNsToSec = 1.0e-9F;
constexpr std::uint64_t kSettingsDebounceNs = 300000000ULL;
constexpr std::uint64_t kMetricsRefreshNs = 250000000ULL;
constexpr float kIntroHoldSec = 0.25F;
constexpr float kIntroFadeSec = 0.40F;

void ApplyOverlayRuntimeSettings(const OverlayState& ov)
{
    if (ov.cfg.settings == nullptr)
    {
        return;
    }
    ApplyRuntimeSettings(*ov.cfg.settings, ov.cfg.audio);
    overlay_detail::SyncEffectiveAudio(ov);
#if BOF3_FEATURE_FAST_CD_LOAD
    psx::SetFastCdLoad(ov.cfg.force_fast_cd_load || ov.cfg.settings->fast_cd_load);
#else
    psx::SetFastCdLoad(false);
#endif
    if (ov.cfg.on_settings_changed)
    {
        ov.cfg.on_settings_changed();
    }
}

void FlushPendingSettingsSave(OverlayState& ov, bool force, std::uint64_t now_ns)
{
    if (!ov.settings_save_dirty || ov.cfg.settings == nullptr)
    {
        return;
    }
    if (!force && now_ns < ov.settings_save_deadline_ns)
    {
        return;
    }
    ov.settings_save_dirty = false;
    (void)SaveSettings(ov.cfg.settings_file, *ov.cfg.settings, ov.cfg.launch_overrides);
}

std::string_view CurrentActiveOverlayName(const OverlayState& ov)
{
    if (ov.cfg.machine == nullptr)
    {
        return {};
    }
    const auto installed = ov.cfg.machine->Images().Installed();
    return (!installed.empty() && installed.back()->name != nullptr) ? installed.back()->name
                                                                     : std::string_view{};
}

MetricsTracker* LiveMetricsTracker(const OverlayState& ov)
{
    return ov.cfg.metrics ? ov.cfg.metrics() : nullptr;
}

void UpdateWarnings(OverlayState& ov, std::uint64_t now_ns)
{
    constexpr std::uint64_t kXrunHoldNs = 5000000000ULL;
    constexpr int kSpikesToWarn = 3;
    constexpr std::size_t kWindow = 120U;
    constexpr float kRewindWarnThreshold = 0.98F;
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
    m.warn_rewind = ov.cfg.settings != nullptr && ov.cfg.settings->rewind_enabled &&
                    m.rewind_budget_mb > 0.0F &&
                    m.rewind_used_mb >= m.rewind_budget_mb * kRewindWarnThreshold;
}

void RefreshRewindMetrics(OverlayState& ov) noexcept
{
#if BOF3_FEATURE_REWIND
    const core::RewindBuffer* rewind = overlay_detail::ActiveRewind(ov);
    ov.metrics.rewind_used_mb =
        rewind != nullptr ? static_cast<float>(rewind->MemoryBytes()) / kBytesPerMb : 0.0F;
    ov.metrics.rewind_frames = overlay_detail::RewindFrameCount(ov);
    ov.metrics.rewind_seconds = overlay_detail::RewindBufferedSeconds(ov);
#else
    (void)ov;
#endif
}

void RefreshLiveMetrics(OverlayState& ov, std::uint64_t now_ns)
{
    ov.metrics.tracker = LiveMetricsTracker(ov);
    const bool visible = ov.cfg.settings != nullptr && ov.cfg.settings->metrics_hud_mode > 0 &&
                         ov.mode != OverlayMode::MainMenu && ov.mode != OverlayMode::Radial;
    if (!visible || (ov.last_metrics_refresh_ns != 0U &&
                     (now_ns - ov.last_metrics_refresh_ns) < kMetricsRefreshNs))
    {
        return;
    }
    ov.last_metrics_refresh_ns = now_ns;
    const frontend::VideoStats vs = frontend::GetVideoStats();
    const frontend::DisplayViewport vp = frontend::GetDisplayViewport();
    const core::ProcessSystemStats sys = core::SampleProcessSystemStats();
    RuntimeMetrics& m = ov.metrics;
    m.audio = ov.cfg.audio != nullptr ? ov.cfg.audio->Stats() : psx::AudioStats{};
    m.internal_res = vs.internal_res;
    m.display_w = static_cast<std::uint32_t>(std::max(1, vp.disp_w));
    m.display_h = static_cast<std::uint32_t>(std::max(1, vp.disp_h));
    m.gpu_batches = vs.gpu_batches;
    m.gpu_triangles = vs.gpu_triangles;
    m.gpu_hazard_flushes = vs.gpu_hazard_flushes;
    m.driver_vsync = vs.driver_vsync;
    m.is_pal = psx::IsPalVideoMode();
    m.ram_used_mb = static_cast<float>(sys.rss_bytes) / kBytesPerMb;
    m.vram_used_mb = static_cast<float>(vs.vram_used_bytes) / kBytesPerMb;
    m.process_cpu_pct = sys.cpu_usage_pct;
    m.cd_cache_hit_pct =
        ov.cfg.disc != nullptr ? static_cast<float>(ov.cfg.disc->CacheStats().HitRatePct()) : 0.0F;
    m.input_gamepad = ov.last_input_gamepad;
    m.connected_gamepads = ov.cfg.input != nullptr ? ov.cfg.input->ConnectedGamepadCount() : 0;
    m.gamepad_poll_us = ov.cfg.input != nullptr ? ov.cfg.input->LastGamepadPollUs() : 0.0F;
    if (MetricsTracker* tracker = LiveMetricsTracker(ov); tracker != nullptr)
    {
        tracker->SetInputPollUs(m.gamepad_poll_us);
        tracker->SetActiveOverlay(CurrentActiveOverlayName(ov));
        m.summary = tracker->ComputeSummary();
    }
    RefreshRewindMetrics(ov);
    UpdateWarnings(ov, now_ns);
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
        overlay_detail::RefreshSlotSummaries(ov);
        return true;
    }
    ov.backend.reset();
    ov.active_backend = nullptr;
    return false;
}

void OnGpuInit(OverlayState& ov, SDL_Window* window, SDL_GPUDevice* device)
{
    if (device == nullptr)
    {
        return;
    }
    SDL_GPUTextureFormat fmt = window != nullptr ? SDL_GetGPUSwapchainTextureFormat(device, window)
                                                 : SDL_GPU_TEXTUREFORMAT_INVALID;
    ov.window = window;
    ov.device = device;
    ov.target_format =
        fmt == SDL_GPU_TEXTUREFORMAT_INVALID ? SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM : fmt;
    if (window != nullptr && ov.cfg.settings != nullptr && ov.cfg.settings->window_width > 0U &&
        ov.cfg.settings->window_height > 0U && !frontend::IsFullscreen())
    {
        SDL_SetWindowSize(window, static_cast<int>(ov.cfg.settings->window_width),
                          static_cast<int>(ov.cfg.settings->window_height));
    }
    ApplyOverlayRuntimeSettings(ov);
}

void HandleWindowFocusOrScale(OverlayState& ov, const SDL_Event& event)
{
    if (event.type == SDL_EVENT_WINDOW_FOCUS_LOST)
    {
        ov.window_focused = false;
        ov.focus_paused = ov.cfg.settings != nullptr && ov.cfg.settings->pause_on_focus_loss;
        overlay_detail::SyncEffectiveAudio(ov);
    }
    else if (event.type == SDL_EVENT_WINDOW_FOCUS_GAINED)
    {
        ov.window_focused = true;
        ov.focus_paused = false;
        overlay_detail::SyncEffectiveAudio(ov);
    }
    else if (event.type == SDL_EVENT_WINDOW_RESIZED && ov.cfg.settings != nullptr &&
             !frontend::IsFullscreen() && event.window.data1 > 0 && event.window.data2 > 0)
    {
        ov.cfg.settings->window_width = static_cast<unsigned>(event.window.data1);
        ov.cfg.settings->window_height = static_cast<unsigned>(event.window.data2);
        overlay_detail::SaveCurrentSettings(ov);
    }
}

bool IsInteractiveInputEvent(Uint32 type) noexcept
{
    return type == SDL_EVENT_KEY_DOWN || type == SDL_EVENT_KEY_UP || type == SDL_EVENT_TEXT_INPUT ||
           type == SDL_EVENT_GAMEPAD_BUTTON_DOWN || type == SDL_EVENT_GAMEPAD_BUTTON_UP ||
           type == SDL_EVENT_GAMEPAD_AXIS_MOTION;
}

bool HandleConsoleToggleKey(OverlayState& ov, const SDL_Event& event)
{
    if (event.type != SDL_EVENT_KEY_DOWN || event.key.repeat || event.key.key != SDLK_GRAVE ||
        ov.cfg.settings == nullptr || !ov.cfg.settings->developer_mode)
    {
        return false;
    }
    if (ov.mode == OverlayMode::Console)
    {
        overlay_detail::CloseAllMenus(ov);
    }
    else if (ov.mode == OverlayMode::Hidden || ov.mode == OverlayMode::MainMenu)
    {
        overlay_detail::OpenConsole(ov);
    }
    return true;
}

void UpdateLastInputDevice(OverlayState& ov, Uint32 type) noexcept
{
    if (type == SDL_EVENT_GAMEPAD_BUTTON_DOWN || type == SDL_EVENT_GAMEPAD_AXIS_MOTION)
    {
        ov.last_input_gamepad = true;
    }
    else if (type == SDL_EVENT_KEY_DOWN || type == SDL_EVENT_MOUSE_BUTTON_DOWN)
    {
        ov.last_input_gamepad = false;
    }
}

void OnSDLEvent(OverlayState& ov, const SDL_Event& event)
{
    HandleWindowFocusOrScale(ov, event);
    UpdateLastInputDevice(ov, event.type);
    if (ov.boot_phase != BootPhase::Running)
    {
        overlay_detail::HandleBootSDLEvent(ov, event);
        return;
    }
    if (ov.rebind.active)
    {
        if (ov.rebind.HandleSDLEvent(event, ov.bindings))
        {
            overlay_detail::SaveCurrentKeybindings(ov);
            overlay_detail::PushToast(ov, "Binding updated", theme::kAccent);
        }
        return;
    }
    if (HandleConsoleToggleKey(ov, event) || event.type == SDL_EVENT_GAMEPAD_ADDED ||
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

void TickTimersAndToasts(OverlayState& ov, float dt_sec)
{
    ov.ui_anim_sec += dt_sec;
    const float target = ov.mode == OverlayMode::MainMenu ? 1.0F : 0.0F;
    const float step = kGameWindowStepSpeedPerSec * dt_sec;
    ov.menu_alpha = ov.menu_alpha < target ? std::min(target, ov.menu_alpha + step)
                                           : std::max(target, ov.menu_alpha - step);
    if (ov.intro_fade_active)
    {
        ov.intro_fade_elapsed_sec += dt_sec;
        ov.intro_fade_active = ov.intro_fade_elapsed_sec < (kIntroHoldSec + kIntroFadeSec);
    }
    for (OsdToast& toast : ov.toasts)
    {
        toast.remaining_sec -= dt_sec;
    }
    std::erase_if(ov.toasts, [](const OsdToast& t) { return t.remaining_sec <= 0.0F; });
    overlay_detail::TickSkinIdleEviction(ov, dt_sec);
}

void DrawIntroFade(const OverlayState& ov)
{
    if (!ov.intro_fade_active || ov.active_backend == nullptr)
    {
        return;
    }
    float alpha = 1.0F;
    if (ov.intro_fade_elapsed_sec > kIntroHoldSec)
    {
        const float t =
            core::Clamp((ov.intro_fade_elapsed_sec - kIntroHoldSec) / kIntroFadeSec, 0.0F, 1.0F);
        alpha = (1.0F - t) * (1.0F - t);
    }
    const ui::Canvas c(ov.active_backend, overlay_detail::CurrentFrame(ov));
    c.Fill(c.Frame().Window(), ui::Color(ui::Color4(0.0F, 0.0F, 0.0F, alpha)));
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
                                 core::Clamp(flash_damp * kFlashDampScale, 0.0F, 1.0F))));
}

bool HasActiveHud(const OverlayState& ov, const Settings* st) noexcept
{
    const bool covered = ov.mode == OverlayMode::MainMenu || ov.mode == OverlayMode::Radial ||
                         ov.mode == OverlayMode::Console;
    const bool has_hud = (st != nullptr && (st->metrics_hud_mode > 0 || st->input_display)) ||
                         ov.mode == OverlayMode::QuickPause || ov.mode == OverlayMode::RewindBar ||
                         !ov.toasts.empty();
    return !covered && has_hud;
}

void DrawGameOverlays(OverlayState& ov)
{
    if (ov.active_backend == nullptr)
    {
        return;
    }
    const ui::UiFrame frame = overlay_detail::CurrentFrame(ov);
    const Settings* st = ov.cfg.settings;
    DrawFlashDamp(ov, frame, st);
    DrawIntroFade(ov);
    if (!HasActiveHud(ov, st))
    {
        return;
    }
    const bool in_rewind = ov.mode == OverlayMode::RewindBar;
    overlay_detail::EnsureSkinAtlasLoaded(ov);
    const theme::UiTheme ui_theme = overlay_detail::ActiveTheme(ov);
    RewindBarViewData rewind = in_rewind ? overlay_detail::RewindView(ov) : RewindBarViewData{};
    constexpr int kDefaultOpacity = 60;
    const HudScene scene{
        .metrics = &ov.metrics,
        .level = st != nullptr ? st->metrics_hud_mode : 0,
        .opacity = st != nullptr ? st->hud_opacity : kDefaultOpacity,
        .corner = st != nullptr ? st->hud_corner : 0,
        .fast_forward = ov.fast_forward_active,
        .ff_speed = st != nullptr ? st->fast_forward_speed : 0U,
        .banner = ov.mode == OverlayMode::QuickPause,
        .input_display = st != nullptr && st->input_display,
        .pad_mask = ov.last_game_pad,
        .toasts = ov.toasts,
        .rewind = in_rewind ? &rewind : nullptr,
        .device = overlay_detail::ActiveDevice(ov),
        .bindings = &ov.bindings,
        .ui_theme = &ui_theme,
    };
    DrawHudScene(ui::Canvas(ov.active_backend, frame), scene);
    if (in_rewind)
    {
        overlay_detail::ApplyRewindView(ov, rewind);
    }
}

std::vector<DynamicChoice> RadialSlotChoices()
{
    std::vector<DynamicChoice> out;
    for (const overlay_detail::OverlayCommandInfo& info : overlay_detail::OverlayCommandCatalog())
    {
        if (info.radial_assignable)
        {
            out.push_back({std::string(info.name), std::string(info.label)});
        }
    }
    for (const SettingSpec& spec : SettingsTable())
    {
        if (overlay_detail::IsRadialSetting(spec))
        {
            out.push_back(
                {std::string("setting:") + std::string(spec.id), std::string(spec.label)});
        }
    }
    return out;
}

void RegisterOverlayDynamicChoices()
{
    RegisterDynamicChoices("audio.device",
                           []()
                           {
                               std::vector<DynamicChoice> out{{"", "Default"}};
                               for (std::string& name : AudioOut::PlaybackDevices())
                               {
                                   out.push_back({name, name});
                               }
                               return out;
                           });
    constexpr std::array<std::string_view, 6> kRadialIds = {
        "radial.slot_1", "radial.slot_2", "radial.slot_3",
        "radial.slot_4", "radial.slot_5", "radial.slot_6",
    };
    for (const std::string_view id : kRadialIds)
    {
        RegisterDynamicChoices(id, &RadialSlotChoices);
    }
}

void ConfigureForcedMenuCapture(OverlayState& ov, std::string_view s)
{
    struct CaptureRoute
    {
        std::string_view name;
        OverlayTab tab;
        ui::SubViewKind sub;
        bool adv;
    };

    static constexpr std::array<CaptureRoute, 10> kRoutes = {{
        {"display", OverlayTab::Display, ui::SubViewKind::None, false},
        {"display_adv", OverlayTab::Display, ui::SubViewKind::None, true},
        {"sound", OverlayTab::Sound, ui::SubViewKind::None, false},
        {"sound_adv", OverlayTab::Sound, ui::SubViewKind::None, true},
        {"controls", OverlayTab::Controls, ui::SubViewKind::None, false},
        {"developer", OverlayTab::Developer, ui::SubViewKind::None, false},
        {"saves", OverlayTab::Game, ui::SubViewKind::SaveStates, false},
        {"boosters", OverlayTab::Game, ui::SubViewKind::Boosters, false},
        {"memcards", OverlayTab::Game, ui::SubViewKind::MemoryCards, false},
        {"radial_slots", OverlayTab::Game, ui::SubViewKind::RadialSlots, false},
    }};
    ov.menu_alpha = 1.0F;
    ov.menu.sub_view = ui::SubViewKind::None;
    ov.menu.tab = static_cast<int>(OverlayTab::Game);
    ov.menu.advanced_open.fill(false);
    for (const CaptureRoute& r : kRoutes)
    {
        if (s == r.name)
        {
            ov.menu.tab = static_cast<int>(r.tab);
            ov.menu.sub_view = r.sub;
            ov.menu.advanced_open[static_cast<std::size_t>(r.tab)] = r.adv;
            return;
        }
    }
}

void DrawForcedConsoleCapture(OverlayState& ov)
{
    overlay_detail::EnsureSkinAtlasLoaded(ov);
    if (ov.console.output.empty())
    {
        ui::ExecuteConsoleCommand(ov.console, "status", ov);
    }
    const ui::Canvas c(ov.active_backend, overlay_detail::CurrentFrame(ov));
    ui::DrawConsole(c, ov.console, overlay_detail::ActiveDevice(ov), ov.bindings,
                    overlay_detail::ActiveTheme(ov));
}

void DrawForcedCaptureSurface(OverlayState& ov)
{
    std::string_view s = ov.cfg.initial_surface;
    constexpr std::string_view kPadSuffix = "_pad";
    if (s.ends_with(kPadSuffix))
    {
        ov.last_input_gamepad = true;
        ov.pad_device = ui::Device::PlayStation;
        s.remove_suffix(kPadSuffix.size());
    }
    if (s == "boot")
    {
        overlay_detail::DrawBootCardFrame(
            ov, "Breath of Fire III", "USA (SLUS-00422)",
            "Select your Breath of Fire III (USA, SLUS-00422) disc image (.cue/.bin/.iso) or "
            "extracted folder to begin.\nChoose a file below, drag and drop it onto this window, "
            "or enter a path.",
            false);
        return;
    }
    if (s == "radial")
    {
        ov.radial.hovered = 0;
        overlay_detail::DrawRadialMode(ov);
        return;
    }
    if (s == "console")
    {
        DrawForcedConsoleCapture(ov);
        return;
    }
    if (s == "toast")
    {
        if (ov.toasts.empty())
        {
            overlay_detail::PushToast(ov, "Saved State — Slot 1",
                                      overlay_detail::ActiveTheme(ov).accent);
            constexpr float kToastMidLifeFrac = 0.5F;
            ov.toasts.back().remaining_sec = ov.toasts.back().total_sec * kToastMidLifeFrac;
        }
        DrawGameOverlays(ov);
        return;
    }
    ConfigureForcedMenuCapture(ov, s);
    overlay_detail::DrawMainMenuShell(ov);
}

ui::NavMask SampleHeldNav(const OverlayState& ov)
{
    int count = 0;
    const bool* keys = SDL_GetKeyboardState(&count);
    constexpr float kNavDeadzoneMin = 0.3F;
    constexpr float kNavDeadzoneMax = 0.9F;
    return ui::SampleNav(
        overlay_detail::ActivePadState(ov), keys, count,
        core::Clamp(ov.bindings.sticks.left_deadzone, kNavDeadzoneMin, kNavDeadzoneMax));
}

ui::Device PadDeviceForKind(PadKind k) noexcept
{
    if (k == PadKind::PlayStation)
    {
        return ui::Device::PlayStation;
    }
    return k == PadKind::Switch ? ui::Device::Switch : ui::Device::Xbox;
}

void UpdateNav(OverlayState& ov, float dt)
{
    ov.nav_fired = 0;
    if (ov.cfg.input != nullptr)
    {
        ov.pad_device = PadDeviceForKind(ov.cfg.input->ActivePadKind());
    }
    if (!overlay_detail::IsInteractiveMode(ov.mode) && ov.boot_phase == BootPhase::Running)
    {
        return;
    }
    const ui::NavMask held = SampleHeldNav(ov);
    if (ov.rebind.active)
    {
        ov.nav.Rearm(held);
        return;
    }
    ov.nav_fired = ov.nav.Update(held, dt);
}

void DrawActiveOverlayLayers(OverlayState& ov)
{
    if (ov.boot_phase != BootPhase::Running)
    {
        overlay_detail::DrawBootCardFrame(ov, ov.boot.title, ov.boot.subtitle, ov.boot.message,
                                          ov.boot_phase == BootPhase::Fatal);
        return;
    }
    if (!ov.cfg.initial_surface.empty())
    {
        DrawForcedCaptureSurface(ov);
        return;
    }
    overlay_detail::DrawMainMenuShell(ov);
    if (ov.mode == OverlayMode::Radial)
    {
        overlay_detail::DrawRadialMode(ov);
    }
    if (ov.mode == OverlayMode::Console)
    {
        overlay_detail::DrawConsoleMode(ov);
    }
    DrawGameOverlays(ov);
}

void OnOverlayFrame(OverlayState& ov)
{
    if (ov.device == nullptr)
    {
        return;
    }
    const std::uint64_t now_ns = SDL_GetTicksNS();
    const float dt = ov.last_tick_ns == 0U
                         ? kDefaultFrameDtSec
                         : core::Clamp(static_cast<float>(now_ns - ov.last_tick_ns) * kNsToSec,
                                       0.0F, kMaxFrameDtSec);
    ov.last_tick_ns = now_ns;
    TickTimersAndToasts(ov, dt);
    FlushPendingSettingsSave(ov, false, now_ns);
    RefreshLiveMetrics(ov, now_ns);
    if (ov.rebind.active &&
        ov.rebind.PollGamepadCapture(overlay_detail::ActivePadState(ov), ov.bindings))
    {
        overlay_detail::SaveCurrentKeybindings(ov);
        overlay_detail::PushToast(ov, "Gamepad binding updated", theme::kAccent);
    }
    if ((!ov.gpu_ready && (!NeedsOverlayUi(ov) || !EnsureOverlayBackend(ov))) ||
        ov.active_backend == nullptr)
    {
        return;
    }
    UpdateNav(ov, dt);
    ov.active_backend->BeginFrame({});
    DrawActiveOverlayLayers(ov);
    ov.active_backend->EndFrame();
}

void ReleaseGpuResources(OverlayState& ov)
{
    if (!ov.gpu_ready)
    {
        return;
    }
    ov.skin_atlas.Release(ov.active_backend);
    overlay_detail::ReleaseSlotTextures(ov);
    if (ov.backend)
    {
        ov.backend->Shutdown();
        ov.backend.reset();
    }
    ov.active_backend = nullptr;
    ov.gpu_ready = false;
}

}

class COverlayBridge final : public frontend::IOverlayHooks, public frontend::IEventListener
{
public:
    explicit COverlayBridge(OverlayState& ov) noexcept : m_ov(ov) {}

    void OnInit(SDL_Window* window, SDL_GPUDevice* device) override
    {
        OnGpuInit(m_ov, window, device);
    }

    void OnPrepare(SDL_GPUCommandBuffer* cmd) override
    {
        if (m_ov.gpu_ready && m_ov.active_backend != nullptr)
        {
            overlay_detail::UploadDirtyThumbnails(m_ov, cmd);
            m_ov.active_backend->PrepareGpu(cmd);
        }
    }

    void OnRender(SDL_GPUCommandBuffer* cmd, SDL_GPURenderPass* pass) override
    {
        if (m_ov.gpu_ready && m_ov.active_backend != nullptr)
        {
            m_ov.active_backend->RenderGpu(cmd, pass);
        }
    }

    void OnFrame() override { OnOverlayFrame(m_ov); }

    void OnDestroy() override
    {
        ReleaseGpuResources(m_ov);
        m_ov.window = nullptr;
        m_ov.device = nullptr;
    }

    void OnEvent(const SDL_Event& event) override { OnSDLEvent(m_ov, event); }

private:
    OverlayState& m_ov;
};

namespace overlay_detail
{

bool OverlayIsPaused(const OverlayState& ov) noexcept
{
    return ov.installed && (ov.mode != OverlayMode::Hidden || ov.focus_paused);
}

bool IsInteractiveMode(OverlayMode mode) noexcept
{
    return mode == OverlayMode::MainMenu || mode == OverlayMode::RewindBar ||
           mode == OverlayMode::Radial || mode == OverlayMode::Console;
}

const std::filesystem::path& OverlayDataDir(const OverlayState& ov) noexcept
{
    return !ov.cfg.data_dir.empty() ? ov.cfg.data_dir : ov.cfg.save_dir;
}

PadDeviceState ActivePadState(const OverlayState& ov)
{
    return ov.cfg.input != nullptr ? ov.cfg.input->GamepadState() : PadDeviceState{};
}

void PushToast(OverlayState& ov, std::string text, ui::Color4 accent)
{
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

void SyncEffectiveAudio(const OverlayState& ov)
{
    if (ov.cfg.settings == nullptr || ov.cfg.audio == nullptr)
    {
        return;
    }
    const Settings& st = *ov.cfg.settings;
    const bool muted = st.muted || (ov.fast_forward_active && st.mute_fast_forward) ||
                       (!ov.window_focused && st.mute_on_focus_loss);
    ov.cfg.audio->SetVolume(st.volume);
    ov.cfg.audio->SetMuted(muted);
    ov.cfg.audio->SetPaused(OverlayIsPaused(ov));
}

void SyncEffectiveVsync(const OverlayState& ov)
{
    if (ov.cfg.settings == nullptr)
    {
        return;
    }
    const bool uncapped_ff =
        ov.fast_forward_active && ov.cfg.settings->fast_forward_speed == kUncappedFastForwardSpeed;
    frontend::SetVsyncMode(uncapped_ff ? frontend::kVsyncLimitless : ov.cfg.settings->vsync_mode);
}

void SaveCurrentSettings(OverlayState& ov)
{
    if (ov.cfg.settings == nullptr)
    {
        return;
    }
    ApplyOverlayRuntimeSettings(ov);
    SyncEffectiveVsync(ov);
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

void SaveCurrentKeybindings(OverlayState& ov)
{
    if (ov.cfg.input != nullptr)
    {
        ov.cfg.input->ApplyBindings(ov.bindings);
    }
    (void)SaveKeybindingsFile(ov.cfg.settings_file, ov.bindings);
}

void SetMode(OverlayState& ov, OverlayMode next)
{
    const OverlayMode prev = ov.mode;
    ov.mode = next;
    ov.radial.open = next == OverlayMode::Radial;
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
    ov.nav.Rearm(SampleHeldNav(ov));
    if (ov.cfg.input != nullptr)
    {
        ov.cfg.input->SetLayer(IsInteractiveMode(next) ? InputLayer::Overlay : InputLayer::Game);
    }
    SyncEffectiveAudio(ov);
    if (prev == OverlayMode::Hidden && next != OverlayMode::Hidden)
    {
        EnsureSkinAtlasLoaded(ov);
        PlayUiSfx(ov, machine::SkinSfxId::Open);
    }
    else if (prev != OverlayMode::Hidden && next == OverlayMode::Hidden)
    {
        PlayUiSfx(ov, machine::SkinSfxId::Cancel);
    }
}

void OpenMenuOnTab(OverlayState& ov, OverlayTab tab)
{
    EnsureSkinAtlasLoaded(ov);
    ov.menu.ResetTransientOnClose();
    ov.menu.tab = static_cast<int>(tab);
    ov.menu.focus[static_cast<std::size_t>(OverlayTab::Game)] = 0;
    if (ov.cfg.input != nullptr)
    {
        ov.bindings = ov.cfg.input->CurrentBindings();
    }
    RefreshSlotSummaries(ov);
    SetMode(ov, OverlayMode::MainMenu);
}

void CloseAllMenus(OverlayState& ov)
{
    SetMode(ov, OverlayMode::Hidden);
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
    OverlayState& ov = *m_state;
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
    ov.metrics.tracker = LiveMetricsTracker(ov);

    RegisterOverlayDynamicChoices();
    m_bridge = std::make_unique<COverlayBridge>(ov);
    frontend::SetOverlayHooks(m_bridge.get());
    frontend::SetHostEventListener(frontend::HostEventPriority::Overlay, m_bridge.get());
    ApplyOverlayRuntimeSettings(ov);
}

void OverlayController::Close()
{
    if (!m_state || !m_state->installed)
    {
        return;
    }
    OverlayState& ov = *m_state;
    FlushPendingSettingsSave(ov, true, 0U);
    frontend::SetOverlayHooks(nullptr);
    frontend::SetHostEventListener(frontend::HostEventPriority::Overlay, nullptr);
    m_bridge.reset();
    ReleaseGpuResources(ov);
#if BOF3_FEATURE_REWIND
    ov.rewind_has_cancel = false;
    std::vector<std::uint8_t>().swap(ov.rewind_cancel_snap);
#endif
    ov.installed = false;
}

bool OverlayController::IsPaused() const
{
    return m_state && overlay_detail::OverlayIsPaused(*m_state);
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
    return core::Clamp(m_state->cfg.settings->fast_forward_speed, kMinFastForwardSpeed,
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
    OverlayState& ov = *m_state;
    ov.ff_polled_this_tick = false;
    const RouterOutput router =
        ov.cfg.input != nullptr ? ov.cfg.input->PollRouter() : RouterOutput{};
    overlay_detail::HandleHotkeys(ov, router);
    overlay_detail::UpdateFastForwardAndRadial(ov, router);
    if (ov.pending_screenshot)
    {
        ov.pending_screenshot = false;
        overlay_detail::DoScreenshot(ov);
    }
    if (overlay_detail::OverlayIsPaused(ov))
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
    overlay_detail::UpdateFastForward(*m_state, router);
    m_state->ff_polled_this_tick = true;
}

void OverlayController::AfterVBlank(const RouterOutput& router, bool presented,
                                    const FrameSample& sample)
{
    if (!m_state || !m_state->installed)
    {
        return;
    }
    OverlayState& ov = *m_state;
    ov.last_game_pad = router.game_pad;
    overlay_detail::HandleHotkeys(ov, router);
    if (ov.ff_polled_this_tick)
    {
        ov.ff_polled_this_tick = false;
        overlay_detail::UpdateRadial(ov, router);
    }
    else
    {
        overlay_detail::UpdateFastForwardAndRadial(ov, router);
    }
    if (ov.pending_screenshot)
    {
        ov.pending_screenshot = false;
        overlay_detail::DoScreenshot(ov);
    }
    if (MetricsTracker* tracker = LiveMetricsTracker(ov); tracker != nullptr)
    {
        tracker->PushSample(sample);
    }
    if (presented)
    {
        overlay_detail::MaybeCaptureRewindSnapshot(ov);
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
    frontend::SetPostAaMode(settings.post_aa_mode);
    frontend::SetDisplayEffect(settings.display_effect);
    frontend::SetTextureFilter(settings.tex_3d_filter);
    frontend::SetTexturePolicy(settings.texture_policy);
    frontend::SetDitherMode(settings.dither_mode);
    frontend::SetColor24Bit(settings.color_24bit);
#else
    frontend::SetInternalResolution(1U);
    frontend::SetPresentLinearFilter(false);
    frontend::SetOutputFilter(static_cast<int>(frontend::OutputFilter::Nearest));
    frontend::SetPostFilter(static_cast<int>(frontend::PostFilter::None));
    frontend::SetTextureFilter(static_cast<int>(frontend::TextureFilter::Nearest));
    frontend::SetTexturePolicy(0);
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
    const auto lat_idx = static_cast<std::size_t>(core::Clamp(settings.audio_latency_mode, 0, 2));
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
        audio->SetOutputMuted(settings.mute_output);
#if !BOF3_FEATURE_AUDIO_FILTERS
        audio->SetLowPassEnabled(false);
        audio->SetDeviceName(settings.audio_device);
#endif
    }
}

}
