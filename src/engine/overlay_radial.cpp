#include "psx/host_platform.h"

#include "engine/keybindings.h"
#include "engine/options.h"
#include "engine/overlay_internal.h"
#include "engine/save_states.h"
#include "engine/ui/canvas.h"
#include "engine/ui/prompts.h"
#include "engine/ui_theme.h"
#include <imgui.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <numbers>
#include <string>

namespace engine::overlay_detail
{
namespace
{
constexpr int kMetricsHudModeCount = 3;
constexpr int kRadialCount = 6;
constexpr int kRadialOpenDelayVBlanks = 5;
constexpr float kTwoPi = 2.0F * std::numbers::pi_v<float>;
constexpr float kHalfPi = 0.5F * std::numbers::pi_v<float>;
constexpr float kRadialStickThreshold = 0.35F;
constexpr int kArcSegments = 18;

constexpr std::array<const char*, kRadialCount> kRadialLabels = {
    "Save State", "Load State", "Rewind", "Fast-Forward", "Screenshot", "Menu",
};

bool ActionHit(std::uint32_t mask, InputAction action)
{
    return (mask & (1U << static_cast<std::size_t>(action))) != 0U;
}

std::string FormatFastForwardLabel(unsigned speed)
{
    return speed == kUncappedFastForwardSpeed ? std::string("Fast-Forward Max")
                                              : std::format("Fast-Forward {}x", speed);
}

void ToggleFastForward()
{
    OverlayState& ov = Ov();
    ov.fast_forward_toggled = !ov.fast_forward_active;
    ov.fast_forward_active = ov.fast_forward_toggled;
    SyncEffectiveAudio();
    SyncEffectiveVsync();
    PushToast(ov.fast_forward_active && ov.cfg.settings != nullptr
                  ? FormatFastForwardLabel(ov.cfg.settings->fast_forward_speed)
                  : "Normal Speed");
}

void ExecuteRadialSelection(int index)
{
    OverlayState& ov = Ov();
    CloseAllMenus();
    switch (index)
    {
    case 0:
        DoSaveSlot(ov.active_slot);
        break;
    case 1:
        DoLoadSlot(ov.active_slot);
        break;
    case 2:
        OpenRewindBar();
        break;
    case 3:
        ToggleFastForward();
        break;
    case 4:
        ov.pending_screenshot = true;
        break;
    case 5:
        OpenMenuOnTab(OverlayTab::Game);
        break;
    default:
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
        else if (ov.mode != OverlayMode::MainMenu)
        {
            OpenMenuOnTab(OverlayTab::Game);
        }
        return true;
    }
    if (ActionHit(trig, InputAction::Help))
    {
        if (ov.mode == OverlayMode::MainMenu &&
            ov.menu.tab == static_cast<int>(OverlayTab::Controls))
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
        "Performance HUD: Off", "Performance HUD: Simple", "Performance HUD: Detailed"};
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
        OpenSoftResetDialog();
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

int PickRadial(ImVec2 center, float inner_r, float outer_r, ImVec2 stick, const ImVec2& mouse,
               bool mouse_moved)
{
    float angle = 0.0F;
    if ((stick.x * stick.x) + (stick.y * stick.y) >= kRadialStickThreshold * kRadialStickThreshold)
    {
        angle = std::atan2(stick.y, stick.x);
    }
    else if (mouse_moved)
    {
        const float dx = mouse.x - center.x;
        const float dy = mouse.y - center.y;
        const float d2 = (dx * dx) + (dy * dy);
        if (d2 < inner_r * inner_r * 0.25F || d2 > outer_r * outer_r * 1.5F)
        {
            return -1;
        }
        angle = std::atan2(dy, dx);
    }
    else
    {
        return -1;
    }
    const float sector = kTwoPi / static_cast<float>(kRadialCount);
    float shifted = std::fmod(angle + kHalfPi + (sector * 0.5F) + kTwoPi, kTwoPi);
    return static_cast<int>(shifted / sector) % kRadialCount;
}

ImVec2 RadialStick(const PadDeviceState& pad)
{
    const auto len2 = [](float x, float y) { return (x * x) + (y * y); };
    if (len2(pad.right_x, pad.right_y) >= len2(pad.left_x, pad.left_y))
    {
        return {pad.right_x, pad.right_y};
    }
    return {pad.left_x, pad.left_y};
}

}

void DrawRadialMode()
{
    OverlayState& ov = Ov();
    const ui::UiFrame frame = CurrentFrame();
    const ui::Canvas c(ImGui::GetForegroundDrawList(), frame, ov.fonts);
    const ImVec2 center(frame.size.x * 0.5F, frame.size.y * 0.5F);
    const float f = c.Px(17.0F);
    const float hint_h = f * 2.4F;
    const float outer = std::min({c.Px(230.0F), (frame.size.x * 0.5F) - c.Px(12.0F),
                                  (frame.size.y * 0.5F) - hint_h - c.Px(8.0F)});
    const float inner = outer * 0.36F;
    ImVec2 stick = RadialStick(ActivePadState());
    const ImGuiIO& io = ImGui::GetIO();
    if (!ov.radial.origin_set)
    {
        ov.radial.origin_set = true;
        ov.radial.mouse_origin = io.MousePos;
    }
    const bool moved =
        io.MousePos.x != ov.radial.mouse_origin.x || io.MousePos.y != ov.radial.mouse_origin.y;
    const float dx = (ImGui::IsKeyDown(ImGuiKey_RightArrow) ? 1.0F : 0.0F) -
                     (ImGui::IsKeyDown(ImGuiKey_LeftArrow) ? 1.0F : 0.0F);
    const float dy = (ImGui::IsKeyDown(ImGuiKey_DownArrow) ? 1.0F : 0.0F) -
                     (ImGui::IsKeyDown(ImGuiKey_UpArrow) ? 1.0F : 0.0F);
    if (dx != 0.0F || dy != 0.0F)
    {
        stick = {dx, dy};
    }
    ov.radial.hovered = PickRadial(center, inner, outer, stick, io.MousePos, moved);

    c.Fill(frame.Window(), ui::Color(theme::kBackdrop, 0.6F));
    c.Note(ui::ProbeKind::Region, "radial",
           ui::Rect{center.x - outer, center.y - outer, center.x + outer, center.y + outer});
    ImDrawList* dl = c.Dl();
    const float sector = kTwoPi / static_cast<float>(kRadialCount);
    for (int i = 0; i < kRadialCount; ++i)
    {
        const bool hot = ov.radial.hovered == i;
        const float a0 = -kHalfPi - (sector * 0.5F) + (static_cast<float>(i) * sector);
        std::array<ImVec2, (kArcSegments + 1) * 2> poly{};
        for (int s = 0; s <= kArcSegments; ++s)
        {
            const float a =
                a0 + (sector * static_cast<float>(s) / static_cast<float>(kArcSegments));
            poly[static_cast<std::size_t>(s)] = {center.x + (std::cos(a) * outer),
                                                 center.y + (std::sin(a) * outer)};
            poly[static_cast<std::size_t>((kArcSegments * 2) + 1 - s)] = {
                center.x + (std::cos(a) * inner), center.y + (std::sin(a) * inner)};
        }
        dl->AddConcavePolyFilled(poly.data(), static_cast<int>(poly.size()),
                                 ui::Color(hot ? theme::kCardActive : theme::kCard));
        dl->AddPolyline(poly.data(), static_cast<int>(poly.size()),
                        ui::Color(hot ? theme::kAccent : theme::kBorder), hot ? c.Px(3.0F) : 1.0F,
                        ImDrawFlags_Closed);
        const float mid = a0 + (sector * 0.5F);
        const float lr = (inner + outer) * 0.5F;
        const std::string label =
            c.Fit(kRadialLabels[static_cast<std::size_t>(i)], f, (outer - inner) * 1.1F, true);
        const ImVec2 t = c.Measure(label, f, true);
        const ImVec2 p(center.x + (std::cos(mid) * lr) - (t.x * 0.5F),
                       center.y + (std::sin(mid) * lr) - (t.y * 0.5F));
        c.Text(p, f, ui::Color(hot ? theme::kAccent : theme::kTextPrimary), label, true);
        c.Note(ui::ProbeKind::Label, label, ui::Rect{p.x, p.y, p.x + t.x, p.y + t.y});
    }
    dl->AddCircleFilled(center, inner - c.Px(2.0F), ui::Color(theme::kRail));
    const bool hit = ov.radial.hovered >= 0;
    const std::string hub =
        hit ? kRadialLabels[static_cast<std::size_t>(ov.radial.hovered)] : "Quick Menu";
    const std::string fit = c.Fit(hub, f * 0.9F, inner * 1.6F, true);
    const ImVec2 ht = c.Measure(fit, f * 0.9F, true);
    c.Text(ImVec2(center.x - (ht.x * 0.5F), center.y - (ht.y * 0.5F)), f * 0.9F,
           ui::Color(theme::kAccent), fit, true);
    const ui::Rect area{center.x - outer, center.y + outer + c.Px(6.0F), center.x + outer,
                        center.y + outer + c.Px(6.0F) + hint_h};
    ui::DrawHints(c, area, f * 0.9F, ui::kRadialHints, ov.bindings, ActiveDevice());
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && hit)
    {
        ExecuteRadialSelection(ov.radial.hovered);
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
    const bool toggle_mode = ov.cfg.settings->fast_forward_toggle;
    if (ff_trig && (toggle_mode || ov.fast_forward_toggled))
    {
        ov.fast_forward_toggled = !ov.fast_forward_toggled;
    }
    ov.fast_forward_active = ov.fast_forward_toggled || (!toggle_mode && ff_down);
    if (ov.fast_forward_active != prev_ff)
    {
        SyncEffectiveAudio();
        SyncEffectiveVsync();
        if (toggle_mode)
        {
            PushToast(ov.fast_forward_active
                          ? FormatFastForwardLabel(ov.cfg.settings->fast_forward_speed)
                          : "Normal Speed");
        }
    }
}

void UpdateFastForwardAndRadial(const RouterOutput& router)
{
    OverlayState& ov = Ov();
    UpdateFastForward(router);
    RadialLatch& r = ov.radial_latch;
    if (!router.radial_held)
    {
        const bool release = ov.mode == OverlayMode::Radial;
        r = RadialLatch{};
        if (release)
        {
            ExecuteRadialSelection(ov.radial.hovered);
        }
        return;
    }
    if (ov.mode == OverlayMode::Radial)
    {
        return;
    }
    if (ov.mode != OverlayMode::Hidden)
    {
        r.armed = false;
        r.held_vblanks = 0;
        return;
    }
    if (r.armed && ++r.held_vblanks >= kRadialOpenDelayVBlanks)
    {
        r.held_vblanks = 0;
        SetMode(OverlayMode::Radial);
    }
}

}
