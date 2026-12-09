#pragma once

#include "core/raii.h"
#if BOF3_FEATURE_REWIND
#include "core/rewind.h"
#endif
#include "engine/keybindings.h"
#include "engine/overlay.h"
#include "engine/saves.h"
#include "engine/ui/backend.h"
#include "engine/ui/console.h"
#include "engine/ui/menu.h"
#include "engine/ui/skin_atlas.h"
#include "engine/ui/theme.h"
#include "engine/ui/views.h"
#include "frontend/host.h"
#include <SDL3/SDL_gpu.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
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
    Game = 0,
    Display = 1,
    Sound = 2,
    Controls = 3,
    Developer = 4,
};

enum class OverlayMode : std::uint8_t
{
    Hidden,
    MainMenu,
    RewindBar,
    Radial,
    QuickPause,
    Console,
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
    int focused_btn = 0;
    bool editing_path = false;
    std::string path_input;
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
    SDL_GPUTextureFormat target_format = SDL_GPU_TEXTUREFORMAT_INVALID;
    std::unique_ptr<ui::Backend> backend;
    ui::Backend* active_backend = nullptr;
    ui::SkinAtlas skin_atlas;
    ui::ConsoleState console;

    OverlayMode mode = OverlayMode::Hidden;
    ui::MenuState menu;
    ui::NavInput nav;
    ui::NavMask nav_fired = 0;
    ui::Device pad_device = ui::Device::Xbox;
    bool bindings_dirty = false;
    float menu_alpha = 0.0F;
    float ui_anim_sec = 0.0F;
    float skin_idle_sec = 0.0F;
    float intro_fade_elapsed_sec = 0.0F;
    bool intro_fade_active = false;
    bool window_focused = true;
    bool focus_paused = false;
    bool fast_forward_toggled = false;
    bool fast_forward_active = false;
    bool ff_polled_this_tick = false;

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
    RadialLatch radial_latch{};
    RuntimeMetrics metrics{};
    std::vector<OsdToast> toasts;

#if BOF3_FEATURE_REWIND
    std::uint64_t last_rewind_vsync = 0;
    std::vector<std::uint8_t> rewind_cancel_snap;
    bool rewind_has_cancel = false;
    std::size_t rewind_cursor = 0;
#endif

    std::uint64_t last_tick_ns = 0;
    bool last_input_gamepad = false;
    bool pending_screenshot = false;
    std::uint32_t last_xruns = 0U;
    std::uint64_t xrun_until_ns = 0U;
    std::uint16_t last_game_pad = 0;
};

namespace overlay_detail
{

inline constexpr float kHalf = 0.5F;

[[nodiscard]] OverlayState* ActiveOverlay() noexcept;
[[nodiscard]] OverlayState& Ov() noexcept;

[[nodiscard]] bool OverlayIsPaused();
[[nodiscard]] bool IsInteractiveMode(OverlayMode mode);
[[nodiscard]] const std::filesystem::path& OverlayDataDir();
[[nodiscard]] PadDeviceState ActivePadState();

void PushToast(std::string text, ui::Color4 accent = theme::kAccent);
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
[[nodiscard]] RewindBarViewData RewindView();
void ApplyRewindView(const RewindBarViewData& bar);
void MaybeCaptureRewindSnapshot();
/// The live rewind buffer (owned by the rewind feature), or null when rewind is off.
[[nodiscard]] core::RewindBuffer* ActiveRewind();
/// Frames held in the rewind buffer (0 when rewind is off).
[[nodiscard]] std::size_t RewindFrameCount();
/// Seconds between two vblank counts at the current video region's rate (0 when `to` < `from`).
[[nodiscard]] float VBlankSpanSeconds(std::uint64_t from, std::uint64_t to);
/// Seconds of history the rewind buffer holds right now, read live from the buffer.
[[nodiscard]] float RewindBufferedSeconds();

enum class OverlayCommand : std::uint8_t
{
    Resume = 0,
    OpenMenu,
    ToggleMenu,
    ToggleHelp,
    ToggleQuickPause,
    SaveActiveSlot,
    LoadActiveSlot,
    PrevSlot,
    NextSlot,
    OpenRewind,
    ToggleRewind,
    ToggleFastForward,
    CycleFastForwardSpeed,
    ToggleFastStory,
    ToggleFullscreen,
    TakeScreenshot,
    CycleMetricsHud,
    ToggleNoEncounters,
    RestoreParty,
    GrantMaxZenny,
    CycleExpMultiplier,
    CycleZennyMultiplier,
    CycleDropRateMultiplier,
    PromptSoftReset,
    SoftReset,
    OpenConsole,
    ExitGame,
    Count,
};

struct OverlayCommandInfo
{
    OverlayCommand id = OverlayCommand::Count;
    std::string_view name;
    std::string_view label;
    bool vanilla_disabled = false;
    bool radial_assignable = false;
};

[[nodiscard]] std::span<const OverlayCommandInfo> OverlayCommandCatalog() noexcept;
[[nodiscard]] const OverlayCommandInfo* FindOverlayCommand(std::string_view name) noexcept;
[[nodiscard]] bool CommandDisabledInVanilla(OverlayCommand cmd) noexcept;
void DispatchCommand(OverlayCommand cmd);

void DrawMainMenuShell();
void BuildMenuModel(OverlayState& ov, ui::Model& model);
void ApplyMenuChanges(OverlayState& ov);
void ExecuteSoftReset();
void OpenSoftResetDialog();
void OpenConsole();
void DrawConsoleMode();
void EnsureSkinAtlasLoaded();
void TickSkinIdleEviction(float dt_sec);
void PlayUiSfx(machine::SkinSfxId id);
[[nodiscard]] theme::UiTheme ActiveTheme();
[[nodiscard]] ui::Device ActiveDevice();
[[nodiscard]] ui::UiFrame CurrentFrame();

void DrawRadialMode();
void HandleHotkeys(const RouterOutput& router);
void UpdateFastForward(const RouterOutput& router);
void UpdateRadial(const RouterOutput& router);
void UpdateFastForwardAndRadial(const RouterOutput& router);

void HandleBootSDLEvent(const SDL_Event& event);
void DrawBootCardFrame(std::string_view heading, std::string_view subtitle,
                       std::string_view message, bool is_fatal);

}

}
