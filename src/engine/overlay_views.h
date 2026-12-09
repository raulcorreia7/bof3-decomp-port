#pragma once

#include "psx/audio.h"
#include "psx/video.h"

#include "engine/cheats.h"
#include "engine/keybindings.h"
#include "engine/metrics.h"
#include "engine/options.h"
#include "engine/save_states.h"
#include "engine/ui_theme.h"
#include <imgui.h>

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

struct SDL_GPUTexture;
union SDL_Event;

namespace engine
{

struct RuntimeMetrics
{
    const MetricsTracker* tracker = nullptr;
    MetricsSummary summary{};

    psx::AudioStats audio{};
    std::uint32_t internal_res = 1U;
    std::uint32_t display_w = 320U;
    std::uint32_t display_h = 240U;
    std::uint32_t gpu_batches = 0U;
    std::uint32_t gpu_triangles = 0U;
    std::uint32_t gpu_hazard_flushes = 0U;
    bool driver_vsync = false;
    bool is_pal = false;
    float cd_cache_hit_pct = 0.0F;
    float ram_used_mb = 0.0F;
    float vram_used_mb = 0.0F;
    float process_cpu_pct = 0.0F;
    bool input_gamepad = false;
    int connected_gamepads = 0;
    float gamepad_poll_us = 0.0F;

    float rewind_used_mb = 0.0F;
    float rewind_budget_mb = 0.0F;
    float rewind_seconds = 0.0F;
    std::size_t rewind_frames = 0U;
};

struct RebindState
{
    bool active = false;
    bool for_pad = false;
    InputAction action = InputAction::Count;
    bool waiting_release = false;
    std::vector<PadToken> peak_pad_chord;

    void Begin(InputAction target, bool pad_mode);
    void Cancel();
    [[nodiscard]] bool HandleSdlEvent(const SDL_Event* event, Keybindings& bindings);
    [[nodiscard]] bool PollGamepadCapture(const PadDeviceState& pad, Keybindings& bindings);
};

struct SaveSlotCard
{
    SaveSlotSummary summary;
    SDL_GPUTexture* texture = nullptr;
};

struct RadialMenuState
{
    bool open = false;
    bool speed_ring = false;
    int hovered = -1;
};

struct RewindBarViewData
{
    std::size_t frame_count = 0;
    std::size_t cursor = 0;
    float buffered_seconds = 0.0F;
    float offset_seconds = 0.0F;
    bool confirm = false;
    bool cancel = false;
    bool changed = false;
};

struct OsdToast
{
    std::string text;
    ImVec4 accent = theme::kAccent;
    float remaining_sec = 0.0F;
    float total_sec = 0.0F;
};

struct OverlayKeyNav
{
    bool up = false;
    bool down = false;
    bool left = false;
    bool right = false;
    bool confirm = false;
    bool back = false;
};

struct OverlayNavInput
{
    bool up = false;
    bool down = false;
    bool left = false;
    bool right = false;
    bool confirm = false;
    bool back = false;
    float dir_x = 0.0F;
    float dir_y = 0.0F;
};

[[nodiscard]] OverlayNavInput ResolveOverlayNav(const PadDeviceState& pad,
                                                const OverlayKeyNav& keys,
                                                float stick_deadzone = kDefaultLeftDeadzone);

void FeedPadNavToImGui(ImGuiIO& io, const PadDeviceState& pad,
                       float stick_deadzone = kDefaultLeftDeadzone);

void SyncGamepadNavToImGui(ImGuiIO& io, const PadDeviceState& pad, bool has_pad, bool active,
                           float stick_deadzone = kDefaultLeftDeadzone);

[[nodiscard]] bool DrawVideoSettingsView(const UiFonts& fonts, Settings& settings);

[[nodiscard]] bool DrawAudioSettingsView(const UiFonts& fonts, Settings& settings);

[[nodiscard]] bool DrawGameplaySettingsCard(const UiFonts& fonts, Settings& settings,
                                            const RuntimeMetrics* metrics);

[[nodiscard]] bool DrawCheatsView(const UiFonts& fonts, CheatSettings& cheats, CCheats* plugin);

[[nodiscard]] bool DrawControlsAndHelpView(const UiFonts& fonts, Keybindings& bindings,
                                           RebindState& rebind, bool& reset_requested);

void DrawPerformanceView(const UiFonts& fonts, const RuntimeMetrics& metrics);

void DrawSaveStatesView(const UiFonts& fonts, std::span<const SaveSlotCard> slots, int& active_slot,
                        int& save_slot_req, int& load_slot_req, int& delete_slot_req);

void DrawRadialQuickMenu(const UiFonts& fonts, RadialMenuState& state, float stick_x, float stick_y,
                         bool& clicked_activate);

void DrawRewindTimelineBar(const UiFonts& fonts, RewindBarViewData& data);

void DrawOsdToasts(const UiFonts& fonts, std::span<const OsdToast> toasts);

void DrawPerfHudPill(const UiFonts& fonts, const RuntimeMetrics& metrics, int hud_mode,
                     bool fast_forward, unsigned ff_speed);

void DrawDisplayPostEffects(const psx::DisplayViewport& vp, int post_shader,
                            float flash_damp_alpha);

void DrawInputDisplayHud(const UiFonts& fonts, std::uint16_t pad_mask);

void DrawPausedPill(const UiFonts& fonts);

void DrawFrametimeOscilloscope(ImDrawList* dl, ImVec2 p0, ImVec2 p1, const MetricsTracker& tracker);
void DrawAudioLatencyGraph(ImDrawList* dl, ImVec2 p0, ImVec2 p1, const MetricsTracker& tracker);
void DrawStageBudgetBar(ImDrawList* dl, ImVec2 p0, ImVec2 p1, const MetricsSummary& summary);

}
