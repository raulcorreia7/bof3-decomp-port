#pragma once

#include "psx/audio.h"

#include "engine/cheats.h"
#include "engine/keybindings.h"
#include "engine/metrics.h"
#include "engine/options.h"
#include "engine/saves.h"
#include "engine/ui/canvas.h"
#include "engine/ui/prompts.h"
#include "engine/ui/theme.h"
#include "frontend/video_sdl3.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

struct SDL_GPUTexture;
union SDL_Event;

namespace engine
{

inline constexpr float kNtscVBlankHz = 59.94F;
inline constexpr float kPalVBlankHz = 50.0F;
inline constexpr float kFrameSpikeFactor = 1.5F;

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
    bool warn_audio = false;
    bool warn_frames = false;
    bool warn_rewind = false;

    [[nodiscard]] float VBlankHz() const noexcept { return is_pal ? kPalVBlankHz : kNtscVBlankHz; }

    /// One emulated vblank in ms: the frame-time target for the current video region.
    [[nodiscard]] float TargetFrameMs() const noexcept { return 1000.0F / VBlankHz(); }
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
    [[nodiscard]] bool HandleSDLEvent(const SDL_Event& event, Keybindings& bindings);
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
    bool origin_set = false;
    int hovered = -1;
    ui::Vec2 mouse_origin{0.0F, 0.0F};
};

struct RadialLatch
{
    bool armed = true;
    int held_vblanks = 0;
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
    ui::Color4 accent = theme::kAccent;
    float remaining_sec = 0.0F;
    float total_sec = 0.0F;
};

struct HudScene
{
    const RuntimeMetrics* metrics = nullptr;
    int level = 0;
    int opacity = 60;
    int corner = 0;
    bool fast_forward = false;
    unsigned ff_speed = 0;
    bool banner = false;
    bool input_display = false;
    std::uint16_t pad_mask = 0;
    std::span<const OsdToast> toasts;
    RewindBarViewData* rewind = nullptr;
    ui::Device device = ui::Device::Keyboard;
    const Keybindings* bindings = nullptr;
    const theme::UiTheme* ui_theme = nullptr;
};

void DrawHudScene(const ui::Canvas& c, const HudScene& scene);

}
