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

struct SettingSpec;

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

[[nodiscard]] bool OverlayIsPaused(const OverlayState& ov) noexcept;
[[nodiscard]] bool IsInteractiveMode(OverlayMode mode) noexcept;
[[nodiscard]] const std::filesystem::path& OverlayDataDir(const OverlayState& ov) noexcept;
[[nodiscard]] PadDeviceState ActivePadState(const OverlayState& ov);

void PushToast(OverlayState& ov, std::string text, ui::Color4 accent = theme::kAccent);
void SyncEffectiveAudio(const OverlayState& ov);
void SyncEffectiveVsync(const OverlayState& ov);
void SaveCurrentSettings(OverlayState& ov);
void SaveCurrentKeybindings(OverlayState& ov);
void SetMode(OverlayState& ov, OverlayMode next);
void OpenMenuOnTab(OverlayState& ov, OverlayTab tab);
void CloseAllMenus(OverlayState& ov);

void ReleaseSlotTextures(OverlayState& ov);
void RefreshSlotSummaries(OverlayState& ov);
void UploadDirtyThumbnails(OverlayState& ov, SDL_GPUCommandBuffer* cmd);
void DoSaveSlot(OverlayState& ov, int slot);
void DoLoadSlot(OverlayState& ov, int slot);
void DoDeleteSlot(OverlayState& ov, int slot);
void DoScreenshot(OverlayState& ov);
void OpenRewindBar(OverlayState& ov);
void CancelRewindBar(OverlayState& ov);
[[nodiscard]] RewindBarViewData RewindView(OverlayState& ov);
void ApplyRewindView(OverlayState& ov, const RewindBarViewData& bar);
void MaybeCaptureRewindSnapshot(OverlayState& ov);
[[nodiscard]] core::RewindBuffer* ActiveRewind(const OverlayState& ov) noexcept;
[[nodiscard]] std::size_t RewindFrameCount(const OverlayState& ov) noexcept;
[[nodiscard]] float VBlankSpanSeconds(std::uint64_t from, std::uint64_t to) noexcept;
[[nodiscard]] float RewindBufferedSeconds(const OverlayState& ov) noexcept;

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
    ReturnToTitle,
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
void DispatchCommand(OverlayState& ov, OverlayCommand cmd);

void DrawMainMenuShell(OverlayState& ov);
void BuildMenuModel(OverlayState& ov, ui::Model& model);
void ApplyMenuChanges(OverlayState& ov);
[[nodiscard]] bool IsRadialSetting(const SettingSpec& spec) noexcept;
[[nodiscard]] ui::Row MakeSettingRow(const SettingSpec& spec, Settings& settings);
void ExecuteSoftReset(OverlayState& ov);
void ExecuteReturnToTitle(OverlayState& ov);
void OpenSoftResetDialog(OverlayState& ov);
void OpenConsole(OverlayState& ov);
void DrawConsoleMode(OverlayState& ov);
void EnsureSkinAtlasLoaded(OverlayState& ov);
void TickSkinIdleEviction(OverlayState& ov, float dt_sec);
void PlayUiSfx(OverlayState& ov, machine::SkinSfxId id);
[[nodiscard]] theme::UiTheme ActiveTheme(const OverlayState& ov);
[[nodiscard]] ui::Device ActiveDevice(const OverlayState& ov);
[[nodiscard]] ui::UiFrame CurrentFrame(const OverlayState& ov);

void DrawRadialMode(OverlayState& ov);
void HandleHotkeys(OverlayState& ov, const RouterOutput& router);
void UpdateFastForward(OverlayState& ov, const RouterOutput& router);
void UpdateRadial(OverlayState& ov, const RouterOutput& router);
void UpdateFastForwardAndRadial(OverlayState& ov, const RouterOutput& router);

void HandleBootSDLEvent(OverlayState& ov, const SDL_Event& event);
void DrawBootCardFrame(OverlayState& ov, std::string_view heading, std::string_view subtitle,
                       std::string_view message, bool is_fatal);

}

}
