#include "engine/keybindings.h"
#include "engine/options.h"
#include "engine/overlay.h"
#include "engine/saves.h"
#include "engine/ui/backend.h"
#include "engine/ui/canvas.h"
#include "engine/ui/internal.h"
#include "engine/ui/prompts.h"
#include "engine/ui/theme.h"
#include "engine/ui/views.h"
#include "frontend/host.h"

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

enum class RadialItem : std::uint8_t
{
    Save = 0,
    Load = 1,
    Rewind = 2,
    FastForward = 3,
    Screenshot = 4,
    Settings = 5,
};

void ExecuteRadialSelection(int index)
{
    OverlayState& ov = Ov();
    CloseAllMenus();
    switch (static_cast<RadialItem>(index))
    {
    case RadialItem::Save:
        DoSaveSlot(ov.active_slot);
        break;
    case RadialItem::Load:
        DoLoadSlot(ov.active_slot);
        break;
    case RadialItem::Rewind:
        OpenRewindBar();
        break;
    case RadialItem::FastForward:
        ToggleFastForward();
        break;
    case RadialItem::Screenshot:
        ov.pending_screenshot = true;
        break;
    case RadialItem::Settings:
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

int PickRadial(ui::Vec2 center, float inner_r, float outer_r, ui::Vec2 stick, const ui::Vec2& mouse,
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
        constexpr float kInnerPickFactor = 0.25F;
        constexpr float kOuterPickFactor = 1.5F;
        if (d2 < (inner_r * inner_r * kInnerPickFactor) ||
            d2 > (outer_r * outer_r * kOuterPickFactor))
        {
            return -1;
        }
        angle = std::atan2(dy, dx);
    }
    else
    {
        return -1;
    }
    constexpr float kSectorHalf = 0.5F;
    const float sector = kTwoPi / static_cast<float>(kRadialCount);
    const float shifted = std::fmod(angle + kHalfPi + (sector * kSectorHalf) + kTwoPi, kTwoPi);
    return static_cast<int>(shifted / sector) % kRadialCount;
}

ui::Vec2 RadialStick(const PadDeviceState& pad)
{
    const auto len2 = [](float x, float y) { return (x * x) + (y * y); };
    if (len2(pad.right_x, pad.right_y) >= len2(pad.left_x, pad.left_y))
    {
        return {pad.right_x, pad.right_y};
    }
    return {pad.left_x, pad.left_y};
}

constexpr float kRadialFontPx = 17.0F;
constexpr float kRadialHintHeightRatio = 2.4F;
constexpr float kRadialOuterMaxPx = 230.0F;
constexpr float kRadialMarginXPx = 12.0F;
constexpr float kRadialMarginYPx = 8.0F;
constexpr float kRadialInnerRatio = 0.36F;
constexpr float kRadialBackdropAlpha = 0.6F;
constexpr float kRadialHotBorderPx = 3.0F;
constexpr float kRadialLabelWidthRatio = 1.1F;
constexpr float kRadialHubInsetPx = 2.0F;
constexpr float kRadialHubFontRatio = 0.9F;
constexpr float kRadialHubWidthRatio = 1.6F;
constexpr float kRadialHintGapPx = 6.0F;
constexpr float kRadialHalf = 0.5F;

ui::Vec2 ComputeRadialStick(const ui::InputState& in)
{
    const ui::Vec2 stick = RadialStick(ActivePadState());
    const float dx = (in.arrow_down[static_cast<std::size_t>(ui::ArrowKey::Right)] ? 1.0F : 0.0F) -
                     (in.arrow_down[static_cast<std::size_t>(ui::ArrowKey::Left)] ? 1.0F : 0.0F);
    const float dy = (in.arrow_down[static_cast<std::size_t>(ui::ArrowKey::Down)] ? 1.0F : 0.0F) -
                     (in.arrow_down[static_cast<std::size_t>(ui::ArrowKey::Up)] ? 1.0F : 0.0F);
    return (dx != 0.0F || dy != 0.0F) ? ui::Vec2{dx, dy} : stick;
}

void DrawRadialSector(const ui::Canvas& c, ui::Vec2 center, float inner, float outer, int index,
                      bool hot, float font_px)
{
    const float sector = kTwoPi / static_cast<float>(kRadialCount);
    const float a0 = -kHalfPi - (sector * kRadialHalf) + (static_cast<float>(index) * sector);
    constexpr std::size_t kPolyVerts = (static_cast<std::size_t>(kArcSegments) + 1U) * 2U;
    std::array<ui::Vec2, kPolyVerts> poly{};
    for (int s = 0; s <= kArcSegments; ++s)
    {
        const float a = a0 + (sector * static_cast<float>(s) / static_cast<float>(kArcSegments));
        poly[static_cast<std::size_t>(s)] = {center.x + (std::cos(a) * outer),
                                             center.y + (std::sin(a) * outer)};
        const std::size_t back_idx =
            (static_cast<std::size_t>(kArcSegments) * 2U) + 1U - static_cast<std::size_t>(s);
        poly[back_idx] = {center.x + (std::cos(a) * inner), center.y + (std::sin(a) * inner)};
    }
    c.ConcavePolyFilled(poly, ui::Color(hot ? theme::kCardActive : theme::kCard));
    c.Polyline(poly, ui::Color(hot ? theme::kAccent : theme::kBorder),
               hot ? c.Px(kRadialHotBorderPx) : 1.0F, true);
    const float mid = a0 + (sector * kRadialHalf);
    const float lr = (inner + outer) * kRadialHalf;
    const std::string label = c.Fit(kRadialLabels[static_cast<std::size_t>(index)], font_px,
                                    (outer - inner) * kRadialLabelWidthRatio, true);
    const ui::Vec2 t = c.Measure(label, font_px, true);
    const ui::Vec2 p(center.x + (std::cos(mid) * lr) - (t.x * kRadialHalf),
                     center.y + (std::sin(mid) * lr) - (t.y * kRadialHalf));
    c.Text(p, font_px, ui::Color(hot ? theme::kAccent : theme::kTextPrimary), label, true);
    c.Note(ui::ProbeKind::Label, label, ui::Rect{p.x, p.y, p.x + t.x, p.y + t.y});
}

void DrawRadialHub(const ui::Canvas& c, ui::Vec2 center, float inner, int hovered, float font_px)
{
    c.CircleFilled(center, inner - c.Px(kRadialHubInsetPx), ui::Color(theme::kRail));
    const std::string hub =
        hovered >= 0 ? kRadialLabels[static_cast<std::size_t>(hovered)] : "Quick Menu";
    const float hub_font = font_px * kRadialHubFontRatio;
    const std::string fit = c.Fit(hub, hub_font, inner * kRadialHubWidthRatio, true);
    const ui::Vec2 ht = c.Measure(fit, hub_font, true);
    c.Text(ui::Vec2(center.x - (ht.x * kRadialHalf), center.y - (ht.y * kRadialHalf)), hub_font,
           ui::Color(theme::kAccent), fit, true);
}

void NotifyFastForwardChange(const OverlayState& ov, bool toggle_mode)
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

void DrawRadialMode()
{
    OverlayState& ov = Ov();
    if (ov.active_backend == nullptr)
    {
        return;
    }
    const ui::UiFrame frame = CurrentFrame();
    const ui::Canvas c(ov.active_backend, frame);
    const ui::Vec2 center(frame.size.x * kRadialHalf, frame.size.y * kRadialHalf);
    const float f = c.Px(kRadialFontPx);
    const float hint_h = f * kRadialHintHeightRatio;
    const float outer =
        std::min({c.Px(kRadialOuterMaxPx), (frame.size.x * kRadialHalf) - c.Px(kRadialMarginXPx),
                  (frame.size.y * kRadialHalf) - hint_h - c.Px(kRadialMarginYPx)});
    const float inner = outer * kRadialInnerRatio;
    const ui::InputState in = c.Input();
    if (!ov.radial.origin_set)
    {
        ov.radial.origin_set = true;
        ov.radial.mouse_origin = in.mouse_pos;
    }
    const bool moved =
        in.mouse_pos.x != ov.radial.mouse_origin.x || in.mouse_pos.y != ov.radial.mouse_origin.y;
    ov.radial.hovered =
        PickRadial(center, inner, outer, ComputeRadialStick(in), in.mouse_pos, moved);

    c.Fill(frame.Window(), ui::Color(theme::kBackdrop, kRadialBackdropAlpha));
    c.Note(ui::ProbeKind::Region, "radial",
           ui::Rect{center.x - outer, center.y - outer, center.x + outer, center.y + outer});
    for (int i = 0; i < kRadialCount; ++i)
    {
        DrawRadialSector(c, center, inner, outer, i, ov.radial.hovered == i, f);
    }
    DrawRadialHub(c, center, inner, ov.radial.hovered, f);
    const float hint_y = center.y + outer + c.Px(kRadialHintGapPx);
    const ui::Rect area{center.x - outer, hint_y, center.x + outer, hint_y + hint_h};
    ui::DrawHints(c, area, f * kRadialHubFontRatio, ui::kRadialHints, ov.bindings, ActiveDevice());
    if (in.mouse_left_clicked && ov.radial.hovered >= 0)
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
        NotifyFastForwardChange(ov, toggle_mode);
    }
}

void UpdateRadial(const RouterOutput& router)
{
    OverlayState& ov = Ov();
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

void UpdateFastForwardAndRadial(const RouterOutput& router)
{
    UpdateFastForward(router);
    UpdateRadial(router);
}

}
