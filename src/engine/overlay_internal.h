#pragma once

#include "psx/host_platform.h"
#include "psx/snapshot.h"

#include "core/raii.h"
#include "engine/keybindings.h"
#include "engine/overlay.h"
#include "engine/overlay_views.h"
#include "engine/save_states.h"
#include "engine/ui_theme.h"
#include <SDL3/SDL_gpu.h>
#include <imgui.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

struct SDL_Window;
union SDL_Event;

namespace engine
{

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

namespace overlay_detail
{

inline constexpr float kNtscVBlanksPerSec = 59.94F;
inline constexpr float kHalf = 0.5F;

[[nodiscard]] OverlayState* ActiveOverlay() noexcept;
[[nodiscard]] OverlayState& Ov() noexcept;

[[nodiscard]] bool OverlayIsPaused();
[[nodiscard]] bool IsInteractiveMode(OverlayMode mode);
[[nodiscard]] const std::filesystem::path& OverlayDataDir();
[[nodiscard]] PadDeviceState ActivePadState();

void PushToast(std::string text, ImVec4 accent = theme::kAccent);
void SyncEffectiveAudio();
void SyncEffectiveVsync();
void SaveCurrentSettings();
void SaveCurrentKeybindings();
void SetMode(OverlayMode next);
void OpenMenuOnTab(OverlayTab tab);
void CloseAllMenus();

void ReleaseSlotTextures();
void RefreshSlotSummaries();
void UploadDirtyThumbnails(SDL_GPUCommandBuffer* cmd);
void DoSaveSlot(int slot);
void DoLoadSlot(int slot);
void DoDeleteSlot(int slot);
void DoScreenshot();
void OpenRewindBar();
void CancelRewindBar();
void DrawRewindMode(float dt_sec);
void MaybeCaptureRewindSnapshot();

void DrawMainMenuShell();
void UpdateMenuGamepadShortcuts();

void DrawRadialMode();
void HandleHotkeys(const RouterOutput& router);
void UpdateFastForward(const RouterOutput& router);
void UpdateFastForwardAndRadial(const RouterOutput& router);

void HandleBootSdlEvent(const SDL_Event& event);
void DrawBootCardFrame(std::string_view heading, std::string_view subtitle,
                       std::string_view message, bool is_fatal);

}

}
