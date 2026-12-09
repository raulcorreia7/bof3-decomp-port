#include "psx/host.h"

#include "engine/keybindings.h"
#include "engine/options.h"
#include "engine/saves.h"
#include "engine/ui/internal.h"
#include "engine/ui/views.h"
#include <imgui.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <string>
#include <utility>

namespace engine::overlay_detail
{
namespace
{
constexpr int kMetricsHudModeCount = 5;

bool ActionHit(std::uint32_t mask, InputAction action)
{
    return (mask & (1U << static_cast<std::size_t>(action))) != 0U;
}

std::string FormatFastForwardLabel(unsigned speed)
{
    return speed == kUncappedFastForwardSpeed ? std::string("Fast-Forward Max")
                                              : std::format("Fast-Forward {}x", speed);
}

void ApplyRadialSpeedSelection(int index)
{
    OverlayState& ov = Ov();
    static constexpr std::array<unsigned, 6> kSpeeds = {1U, 2U, 3U,
                                                        4U, 8U, kUncappedFastForwardSpeed};
    if (ov.cfg.settings == nullptr || index < 0 || std::cmp_greater_equal(index, kSpeeds.size()))
    {
        CloseAllMenus();
        return;
    }
    const unsigned chosen = kSpeeds[static_cast<std::size_t>(index)];
    CloseAllMenus();
    if (chosen == 1U)
    {
        ov.fast_forward_toggled = false;
        ov.fast_forward_active = false;
        SyncEffectiveAudio();
        SyncEffectiveVsync();
        PushToast("Normal Speed");
        return;
    }
    ov.cfg.settings->fast_forward_speed = chosen;
    ov.fast_forward_toggled = true;
    ov.fast_forward_active = true;
    SaveCurrentSettings();
    PushToast(FormatFastForwardLabel(chosen));
}

void ExecuteRadialSelection(int index)
{
    OverlayState& ov = Ov();
    if (ov.radial.speed_ring)
    {
        ApplyRadialSpeedSelection(index);
        return;
    }
    if (index == static_cast<int>(RadialAction::FastForward))
    {
        ov.radial.speed_ring = true;
        ov.radial.hovered = -1;
        return;
    }
    CloseAllMenus();
    switch (static_cast<RadialAction>(index))
    {
    case RadialAction::QuickSave:
        DoSaveSlot(ov.active_slot);
        break;
    case RadialAction::QuickLoad:
        DoLoadSlot(ov.active_slot);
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
        ov.pending_screenshot = true;
        break;
    case RadialAction::Video:
        OpenMenuOnTab(OverlayTab::Video);
        break;
    case RadialAction::Menu:
        OpenMenuOnTab(OverlayTab::Saves);
        break;
    }
}

bool HandleMenuAndHelpHotkeys(std::uint32_t trig)
{
    OverlayState& ov = Ov();
    if (ActionHit(trig, InputAction::Menu))
    {
        if (ov.mode == OverlayMode::RewindBar)
        {
            CancelRewindBar();
        }
        else if (ov.mode == OverlayMode::MainMenu)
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
        if (ov.mode == OverlayMode::MainMenu && ov.tab == OverlayTab::ControlsSystem)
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
    OverlayState& ov = Ov();
    if (ActionHit(trig, InputAction::Fullscreen) && ov.cfg.settings != nullptr)
    {
        ov.cfg.settings->fullscreen = !psx::IsFullscreen();
        SaveCurrentSettings();
    }
    if (ActionHit(trig, InputAction::Screenshot))
    {
        ov.pending_screenshot = true;
    }
    if (ActionHit(trig, InputAction::PrevSlot))
    {
        ov.active_slot = (ov.active_slot <= 1) ? kSaveStateSlotCount : (ov.active_slot - 1);
        PushToast(std::format("Quick Slot {}", ov.active_slot));
    }
    if (ActionHit(trig, InputAction::NextSlot))
    {
        ov.active_slot = (ov.active_slot >= kSaveStateSlotCount) ? 1 : (ov.active_slot + 1);
        PushToast(std::format("Quick Slot {}", ov.active_slot));
    }
    if (ActionHit(trig, InputAction::QuickSave))
    {
        DoSaveSlot(ov.active_slot);
    }
    if (ActionHit(trig, InputAction::QuickLoad))
    {
        DoLoadSlot(ov.active_slot);
    }
}

void CycleFastForwardSpeed()
{
    OverlayState& ov = Ov();
    if (ov.cfg.settings == nullptr)
    {
        return;
    }
    static constexpr std::array<unsigned, 5> kCycle = {2U, 3U, 4U, 8U, kUncappedFastForwardSpeed};
    std::size_t idx = 0U;
    for (std::size_t i = 0; i < kCycle.size(); ++i)
    {
        if (kCycle[i] == ov.cfg.settings->fast_forward_speed)
        {
            idx = (i + 1U) % kCycle.size();
            break;
        }
    }
    ov.cfg.settings->fast_forward_speed = kCycle[idx];
    SaveCurrentSettings();
    PushToast(FormatFastForwardLabel(kCycle[idx]));
}

void CycleMetricsHudMode()
{
    OverlayState& ov = Ov();
    if (ov.cfg.settings == nullptr)
    {
        return;
    }
    ov.cfg.settings->metrics_hud_mode =
        (ov.cfg.settings->metrics_hud_mode + 1) % kMetricsHudModeCount;
    ov.cfg.settings->show_fps = (ov.cfg.settings->metrics_hud_mode > 0);
    SaveCurrentSettings();
    static constexpr std::array<const char*, kMetricsHudModeCount> kNames = {
        "Metrics HUD: Off", "Metrics HUD: Horizontal Bar", "Metrics HUD: Compact",
        "Metrics HUD: Frametime Graph", "Metrics HUD: Full Systems"};
    PushToast(kNames[static_cast<std::size_t>(ov.cfg.settings->metrics_hud_mode)]);
}

void HandleSessionHotkeys(std::uint32_t trig)
{
    OverlayState& ov = Ov();
    if (ActionHit(trig, InputAction::Rewind))
    {
        if (ov.mode == OverlayMode::RewindBar)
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
        if (ov.mode == OverlayMode::QuickPause)
        {
            CloseAllMenus();
        }
        else if (ov.mode == OverlayMode::Hidden)
        {
            SetMode(OverlayMode::QuickPause);
        }
    }
    if (ActionHit(trig, InputAction::SoftReset))
    {
        OpenMenuOnTab(OverlayTab::ControlsSystem);
        ov.confirm_reset_open = true;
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

}

void DrawRadialMode()
{
    OverlayState& ov = Ov();
    const PadDeviceState pad = ActivePadState();
    const OverlayKeyNav keys{
        .up = ImGui::IsKeyDown(ImGuiKey_UpArrow),
        .down = ImGui::IsKeyDown(ImGuiKey_DownArrow),
        .left = ImGui::IsKeyDown(ImGuiKey_LeftArrow),
        .right = ImGui::IsKeyDown(ImGuiKey_RightArrow),
    };
    const OverlayNavInput nav = ResolveOverlayNav(pad, keys, ov.bindings.sticks.left_deadzone);
    bool clicked = false;
    DrawRadialQuickMenu(ov.fonts, ov.radial, nav.dir_x, nav.dir_y, clicked);
    const bool confirmed = ImGui::IsKeyPressed(ImGuiKey_Enter) ||
                           ImGui::IsKeyPressed(ImGuiKey_KeypadEnter) ||
                           ImGui::IsKeyPressed(ImGuiKey_GamepadFaceDown);
    const bool cancelled =
        ImGui::IsKeyPressed(ImGuiKey_Escape) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight);
    if (clicked || (confirmed && ov.radial.hovered >= 0))
    {
        ExecuteRadialSelection(ov.radial.hovered);
    }
    else if (cancelled)
    {
        CloseAllMenus();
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
    OverlayState& ov = Ov();
    if (ov.cfg.settings == nullptr || ov.mode != OverlayMode::Hidden)
    {
        return;
    }
    const bool ff_down = ActionHit(router.shell_active, InputAction::FastForward);
    const bool ff_trig = ActionHit(router.shell_triggers, InputAction::FastForward);
    const bool prev_ff = ov.fast_forward_active;
    if (ov.cfg.settings->fast_forward_toggle)
    {
        if (ff_trig)
        {
            ov.fast_forward_toggled = !ov.fast_forward_toggled;
        }
        ov.fast_forward_active = ov.fast_forward_toggled;
    }
    else
    {
        ov.fast_forward_active = ff_down;
    }
    if (ov.fast_forward_active != prev_ff)
    {
        SyncEffectiveAudio();
        SyncEffectiveVsync();
        if (ov.cfg.settings->fast_forward_toggle)
        {
            PushToast(ov.fast_forward_active
                          ? FormatFastForwardLabel(ov.cfg.settings->fast_forward_speed)
                          : "Normal Speed");
        }
    }
}

void UpdateRadial(const RouterOutput& router)
{
    OverlayState& ov = Ov();
    if (router.radial_held && !ov.prev_radial_held && ov.mode == OverlayMode::Hidden)
    {
        SetMode(OverlayMode::Radial);
    }
    else if (!router.radial_held && ov.prev_radial_held && ov.mode == OverlayMode::Radial)
    {
        ExecuteRadialSelection(ov.radial.hovered);
    }
    ov.prev_radial_held = router.radial_held;
}

void UpdateFastForwardAndRadial(const RouterOutput& router)
{
    UpdateFastForward(router);
    UpdateRadial(router);
}

}
