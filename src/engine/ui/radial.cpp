#if BOF3_FEATURE_CHEATS
#include "engine/cheats.h"
#endif
#include "engine/keybindings.h"
#include "engine/options.h"
#include "engine/overlay.h"
#include "engine/saves.h"
#include "engine/settings_table.h"
#include "engine/ui/backend.h"
#include "engine/ui/canvas.h"
#include "engine/ui/internal.h"
#include "engine/ui/prompts.h"
#include "engine/ui/theme.h"
#include "engine/ui/views.h"
#include "engine/ui/widgets.h"
#include "frontend/host.h"
#include "machine/ui_skin.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <numbers>
#include <span>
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

constexpr std::array<OverlayCommand, kRadialCount> kDefaultRadialCommands = {
    OverlayCommand::SaveActiveSlot,    OverlayCommand::LoadActiveSlot,
#if BOF3_FEATURE_REWIND
    OverlayCommand::OpenRewind,
#else
    OverlayCommand::ToggleQuickPause,
#endif
#if BOF3_FEATURE_FAST_FORWARD
    OverlayCommand::ToggleFastForward,
#else
    OverlayCommand::ToggleFullscreen,
#endif
#if BOF3_FEATURE_FAST_STORY
    OverlayCommand::ToggleFastStory,
#elif BOF3_FEATURE_SCREENSHOT
    OverlayCommand::TakeScreenshot,
#else
    OverlayCommand::ToggleQuickPause,
#endif
    OverlayCommand::OpenMenu,
};

bool ActionHit(std::uint32_t mask, InputAction action)
{
    return (mask & (1U << static_cast<std::size_t>(action))) != 0U;
}

#if BOF3_FEATURE_FAST_FORWARD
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
                  : "Normal Speed",
              ActiveTheme().accent);
}
#endif

#if BOF3_FEATURE_FAST_STORY
void ToggleFastStory()
{
    OverlayState& ov = Ov();
    if (ov.cfg.settings == nullptr)
    {
        return;
    }
    ov.cfg.settings->fast_story = !ov.cfg.settings->fast_story;
    SaveCurrentSettings();
    PushToast(ov.cfg.settings->fast_story ? "Fast Story ON" : "Fast Story OFF",
              ActiveTheme().accent);
}
#endif

void ToggleMenuCommand()
{
    OverlayState& ov = Ov();
    if (ov.mode == OverlayMode::RewindBar)
    {
        CancelRewindBar();
    }
    else if (ov.mode == OverlayMode::MainMenu && !ov.menu.dialog)
    {
        CloseAllMenus();
    }
    else if (ov.mode != OverlayMode::MainMenu)
    {
        OpenMenuOnTab(OverlayTab::Game);
    }
}

void ToggleHelpCommand()
{
    OverlayState& ov = Ov();
    if (ov.mode == OverlayMode::MainMenu && ov.menu.tab == static_cast<int>(OverlayTab::Controls))
    {
        CloseAllMenus();
    }
    else
    {
        OpenMenuOnTab(OverlayTab::Controls);
    }
}

void ToggleQuickPauseCommand()
{
    OverlayState& ov = Ov();
    if (ov.mode == OverlayMode::QuickPause)
    {
        CloseAllMenus();
    }
    else if (ov.mode == OverlayMode::Hidden)
    {
        SetMode(OverlayMode::QuickPause);
    }
}

void StepActiveSlot(int delta)
{
    OverlayState& ov = Ov();
    ov.active_slot = ((ov.active_slot - 1 + delta + kSaveStateSlotCount) % kSaveStateSlotCount) + 1;
    PushToast(std::format("Quick Slot {}", ov.active_slot), ActiveTheme().accent);
}

#if BOF3_FEATURE_FAST_FORWARD
void CycleFastForwardSpeed()
{
    OverlayState& ov = Ov();
    const SettingSpec* spec = FindSetting("gameplay.fast_forward_speed");
    if (ov.cfg.settings == nullptr || spec == nullptr || spec->choices.empty())
    {
        return;
    }
    const int cur_idx =
        ChoiceIndexForValue(*spec, static_cast<int>(ov.cfg.settings->fast_forward_speed));
    const int next_idx = (cur_idx + 1) % static_cast<int>(spec->choices.size());
    const auto next_val = static_cast<unsigned>(ChoiceValueForIndex(*spec, next_idx));
    ov.cfg.settings->fast_forward_speed = next_val;
    SaveCurrentSettings();
    PushToast(FormatFastForwardLabel(next_val), ActiveTheme().accent);
}
#endif

#if BOF3_FEATURE_HUD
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
    PushToast(kNames[static_cast<std::size_t>(ov.cfg.settings->metrics_hud_mode)],
              ActiveTheme().accent);
}
#endif

#if BOF3_FEATURE_CHEATS
void ToggleNoEncountersCommand()
{
    OverlayState& ov = Ov();
    if (ov.cfg.settings == nullptr)
    {
        return;
    }
    ov.cfg.settings->cheats.no_random_encounters = !ov.cfg.settings->cheats.no_random_encounters;
    if (ov.cfg.cheats != nullptr)
    {
        ov.cfg.cheats->SetSettings(ov.cfg.settings->cheats);
    }
    SaveCurrentSettings();
    PushToast(ov.cfg.settings->cheats.no_random_encounters ? "No Encounters ON"
                                                           : "No Encounters OFF",
              ActiveTheme().accent);
}

void RunCheatCommand(void (CCheats::*fn)(), const char* msg)
{
    if (CCheats* cheats = Ov().cfg.cheats; cheats != nullptr)
    {
        (cheats->*fn)();
        PushToast(msg, ActiveTheme().accent);
    }
}

void RestorePartyCommand()
{
    RunCheatCommand(&CCheats::RequestRestoreParty, "Party HP / AP restored");
}

void GrantMaxZennyCommand()
{
    RunCheatCommand(&CCheats::RequestMaxZenny, "Granted Max Zenny");
}

void CycleCheatMultiplierCommand(int CheatSettings::* field, std::string_view label)
{
    OverlayState& ov = Ov();
    if (ov.cfg.settings == nullptr)
    {
        return;
    }
    int& mult = ov.cfg.settings->cheats.*field;
    mult = NextCheatMultiplier(mult);
    if (ov.cfg.cheats != nullptr)
    {
        ov.cfg.cheats->SetSettings(ov.cfg.settings->cheats);
    }
    SaveCurrentSettings();
    PushToast(std::format("{} {}x", label, mult), ActiveTheme().accent);
}
#endif

struct CommandSpec
{
    OverlayCommandInfo info;
    void (*run)();
};

constexpr auto kCommandTable = std::to_array<CommandSpec>({
    {{OverlayCommand::Resume, "close", "Resume", false, false}, [] { CloseAllMenus(); }},
    {{OverlayCommand::OpenMenu, "menu", "Menu", false, true},
     [] { OpenMenuOnTab(OverlayTab::Game); }},
    {{OverlayCommand::ToggleMenu, "toggle_menu", "Menu", false, false}, ToggleMenuCommand},
    {{OverlayCommand::ToggleHelp, "help_tab", "Controls", false, false}, ToggleHelpCommand},
    {{OverlayCommand::ToggleQuickPause, "pause", "Pause", false, true}, ToggleQuickPauseCommand},
    {{OverlayCommand::SaveActiveSlot, "save", "Save State", true, true},
     [] { DoSaveSlot(Ov().active_slot); }},
    {{OverlayCommand::LoadActiveSlot, "load", "Load State", true, true},
     [] { DoLoadSlot(Ov().active_slot); }},
    {{OverlayCommand::PrevSlot, "prev_slot", "Prev Slot", true, false}, [] { StepActiveSlot(-1); }},
    {{OverlayCommand::NextSlot, "next_slot", "Next Slot", true, false}, [] { StepActiveSlot(1); }},
#if BOF3_FEATURE_REWIND
    {{OverlayCommand::OpenRewind, "rewind", "Rewind", true, true},
     []
     {
         CloseAllMenus();
         OpenRewindBar();
     }},
    {{OverlayCommand::ToggleRewind, "toggle_rewind", "Rewind", true, false},
     []
     {
         if (Ov().mode == OverlayMode::RewindBar)
         {
             CancelRewindBar();
         }
         else
         {
             OpenRewindBar();
         }
     }},
#endif
#if BOF3_FEATURE_FAST_FORWARD
    {{OverlayCommand::ToggleFastForward, "fast_forward", "Fast-Forward", true, true},
     ToggleFastForward},
    {{OverlayCommand::CycleFastForwardSpeed, "ff_speed", "FF Speed", true, false},
     CycleFastForwardSpeed},
#endif
#if BOF3_FEATURE_FAST_STORY
    {{OverlayCommand::ToggleFastStory, "fast_story", "Fast Story", true, true}, ToggleFastStory},
#endif
    {{OverlayCommand::ToggleFullscreen, "fullscreen", "Fullscreen", false, true},
     []
     {
         if (OverlayState& ov = Ov(); ov.cfg.settings != nullptr)
         {
             ov.cfg.settings->fullscreen = !frontend::IsFullscreen();
             SaveCurrentSettings();
         }
     }},
#if BOF3_FEATURE_SCREENSHOT
    {{OverlayCommand::TakeScreenshot, "screenshot", "Screenshot", false, true},
     []
     {
         OverlayState& ov = Ov();
         if (ov.mode != OverlayMode::Hidden)
         {
             CloseAllMenus();
         }
         ov.pending_screenshot = true;
     }},
#endif
#if BOF3_FEATURE_HUD
    {{OverlayCommand::CycleMetricsHud, "hud_cycle", "Cycle HUD", false, true}, CycleMetricsHudMode},
#endif
#if BOF3_FEATURE_CHEATS
    {{OverlayCommand::ToggleNoEncounters, "no_encounters", "No Encounters", true, true},
     ToggleNoEncountersCommand},
    {{OverlayCommand::RestoreParty, "heal_party", "Heal Party", true, true}, RestorePartyCommand},
    {{OverlayCommand::GrantMaxZenny, "max_zenny", "Max Zenny", true, true}, GrantMaxZennyCommand},
    {{OverlayCommand::CycleExpMultiplier, "cycle_exp_multiplier", "EXP Mult", true, true},
     [] { CycleCheatMultiplierCommand(&CheatSettings::exp_multiplier, "EXP Multiplier"); }},
    {{OverlayCommand::CycleZennyMultiplier, "cycle_zenny_multiplier", "Zenny Mult", true, true},
     [] { CycleCheatMultiplierCommand(&CheatSettings::zenny_multiplier, "Zenny Multiplier"); }},
    {{OverlayCommand::CycleDropRateMultiplier, "cycle_drop_rate_multiplier", "Drop Mult", true,
      true},
     [] { CycleCheatMultiplierCommand(&CheatSettings::drop_rate_multiplier, "Drop Rate"); }},
#endif
    {{OverlayCommand::PromptSoftReset, "prompt_reset", "Soft Reset", false, false},
     OpenSoftResetDialog},
    {{OverlayCommand::SoftReset, "soft_reset", "Soft Reset", false, false}, ExecuteSoftReset},
    {{OverlayCommand::OpenConsole, "console", "Console", false, false}, OpenConsole},
    {{OverlayCommand::ExitGame, "quit", "Exit Game", false, false},
     [] { frontend::RequestQuit(); }},
});

constexpr auto kCommandInfos = []()
{
    std::array<OverlayCommandInfo, kCommandTable.size()> out{};
    for (std::size_t i = 0U; i < kCommandTable.size(); ++i)
    {
        out[i] = kCommandTable[i].info;
    }
    return out;
}();

const CommandSpec* FindCommandSpec(OverlayCommand cmd) noexcept
{
    for (const CommandSpec& spec : kCommandTable)
    {
        if (spec.info.id == cmd)
        {
            return &spec;
        }
    }
    return nullptr;
}

const OverlayCommandInfo& ResolveRadialSlot(const OverlayState& ov, int index) noexcept
{
    const auto idx = static_cast<std::size_t>(std::clamp(index, 0, kRadialCount - 1));
    if (ov.cfg.settings != nullptr)
    {
        if (const OverlayCommandInfo* found =
                FindOverlayCommand(ov.cfg.settings->radial_slots[idx]);
            found != nullptr && found->radial_assignable)
        {
            return *found;
        }
    }
    if (const CommandSpec* fallback = FindCommandSpec(kDefaultRadialCommands[idx]);
        fallback != nullptr)
    {
        return fallback->info;
    }
    return kCommandInfos[0];
}

struct HotkeyCommand
{
    InputAction action;
    OverlayCommand cmd;
    bool exclusive;
};

constexpr std::array<HotkeyCommand, 13> kHotkeyCommands = {{
    {InputAction::Menu, OverlayCommand::ToggleMenu, true},
    {InputAction::Help, OverlayCommand::ToggleHelp, true},
    {InputAction::Fullscreen, OverlayCommand::ToggleFullscreen, false},
    {InputAction::Screenshot, OverlayCommand::TakeScreenshot, false},
    {InputAction::PrevSlot, OverlayCommand::PrevSlot, false},
    {InputAction::NextSlot, OverlayCommand::NextSlot, false},
    {InputAction::QuickSave, OverlayCommand::SaveActiveSlot, false},
    {InputAction::QuickLoad, OverlayCommand::LoadActiveSlot, false},
    {InputAction::Rewind, OverlayCommand::ToggleRewind, false},
    {InputAction::Pause, OverlayCommand::ToggleQuickPause, false},
    {InputAction::SoftReset, OverlayCommand::PromptSoftReset, false},
    {InputAction::FastForwardCycle, OverlayCommand::CycleFastForwardSpeed, false},
    {InputAction::MetricsHud, OverlayCommand::CycleMetricsHud, false},
}};

void ExecuteRadialSelection(int index)
{
    const OverlayState& ov = Ov();
    const OverlayCommand cmd = ResolveRadialSlot(ov, index).id;
    CloseAllMenus();
    if (index < 0 || index >= kRadialCount)
    {
        return;
    }
    DispatchCommand(cmd);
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
constexpr float kRadialHubFontRatio = 0.88F;
constexpr float kRadialSubFontRatio = 0.72F;
constexpr float kRadialHubWidthRatio = 1.6F;
constexpr float kRadialHintGapPx = 6.0F;
constexpr float kRadialHalf = 0.5F;

std::string FastForwardBadge(const OverlayState& ov)
{
    if (!ov.fast_forward_active)
    {
        return {};
    }
    const unsigned spd = ov.cfg.settings != nullptr ? ov.cfg.settings->fast_forward_speed : 4U;
    return spd == kUncappedFastForwardSpeed ? "ON Max" : std::format("ON {}x", spd);
}

#if BOF3_FEATURE_CHEATS
std::string CheatBadgeText(const Settings* settings, OverlayCommand cmd)
{
    if (settings == nullptr)
    {
        return {};
    }
    if (cmd == OverlayCommand::ToggleNoEncounters)
    {
        return settings->cheats.no_random_encounters ? "ON" : "";
    }

    struct MultBadgeSpec
    {
        OverlayCommand cmd;
        int CheatSettings::* field;
    };

    constexpr std::array<MultBadgeSpec, 3> kMultSpecs = {{
        {OverlayCommand::CycleExpMultiplier, &CheatSettings::exp_multiplier},
        {OverlayCommand::CycleZennyMultiplier, &CheatSettings::zenny_multiplier},
        {OverlayCommand::CycleDropRateMultiplier, &CheatSettings::drop_rate_multiplier},
    }};
    for (const MultBadgeSpec& spec : kMultSpecs)
    {
        if (spec.cmd == cmd)
        {
            return std::format("{}x", settings->cheats.*(spec.field));
        }
    }
    return {};
}
#endif

std::string RadialBadgeText(const OverlayState& ov, int index)
{
    const OverlayCommand cmd = ResolveRadialSlot(ov, index).id;
    switch (cmd)
    {
    case OverlayCommand::SaveActiveSlot:
    case OverlayCommand::LoadActiveSlot:
    {
        const bool occ = ov.slots[static_cast<std::size_t>(ov.active_slot - 1)].summary.occupied;
        return occ ? std::format("Slot {}", ov.active_slot) : "Empty";
    }
    case OverlayCommand::ToggleFastForward:
        return FastForwardBadge(ov);
#if BOF3_FEATURE_FAST_STORY
    case OverlayCommand::ToggleFastStory:
        return (ov.cfg.settings != nullptr && ov.cfg.settings->fast_story) ? "ON" : "";
#endif
    case OverlayCommand::OpenRewind:
        return ov.metrics.rewind_seconds > 0.0F ? std::format("{:.0f}s", ov.metrics.rewind_seconds)
                                                : "";
    default:
#if BOF3_FEATURE_CHEATS
        return CheatBadgeText(ov.cfg.settings, cmd);
#else
        return {};
#endif
    }
}

void StepRadialSlotCycle(OverlayState& ov)
{
    if (ov.cfg.vanilla)
    {
        return;
    }
    if ((ov.nav_fired & ui::Bit(ui::NavKey::TabPrev)) != 0U)
    {
        ov.active_slot = (ov.active_slot <= 1) ? kSaveStateSlotCount : (ov.active_slot - 1);
        PlayUiSfx(machine::SkinSfxId::Toggle);
    }
    else if ((ov.nav_fired & ui::Bit(ui::NavKey::TabNext)) != 0U)
    {
        ov.active_slot = (ov.active_slot >= kSaveStateSlotCount) ? 1 : (ov.active_slot + 1);
        PlayUiSfx(machine::SkinSfxId::Toggle);
    }
}

bool StepRadialDirection(OverlayState& ov)
{
    if ((ov.nav_fired & ui::Bit(ui::NavKey::Left)) != 0U)
    {
        ov.radial.hovered = ov.radial.hovered < 0
                                ? (kRadialCount - 1)
                                : ((ov.radial.hovered + kRadialCount - 1) % kRadialCount);
        PlayUiSfx(machine::SkinSfxId::Move);
        return true;
    }
    if ((ov.nav_fired & ui::Bit(ui::NavKey::Right)) != 0U)
    {
        ov.radial.hovered = ov.radial.hovered < 0 ? 0 : ((ov.radial.hovered + 1) % kRadialCount);
        PlayUiSfx(machine::SkinSfxId::Move);
        return true;
    }
    return false;
}

std::size_t RadialCommandIcon16(OverlayCommand cmd) noexcept
{
    constexpr std::size_t kIconSave = 12U;
    constexpr std::size_t kIconLoad = 13U;
    constexpr std::size_t kIconRewind = 6U;
    constexpr std::size_t kIconFastForward = 4U;
    constexpr std::size_t kIconFastStory = 14U;
    constexpr std::size_t kIconMenu = 10U;
    constexpr std::size_t kIconShot = 15U;
    constexpr std::size_t kIconHeal = 8U;
    constexpr std::size_t kIconZenny = 16U;
    constexpr std::size_t kIconDefault = 9U;
    switch (cmd)
    {
    case OverlayCommand::SaveActiveSlot:
        return kIconSave;
    case OverlayCommand::LoadActiveSlot:
        return kIconLoad;
    case OverlayCommand::OpenRewind:
        return kIconRewind;
    case OverlayCommand::ToggleFastForward:
        return kIconFastForward;
    case OverlayCommand::ToggleFastStory:
        return kIconFastStory;
    case OverlayCommand::OpenMenu:
        return kIconMenu;
    case OverlayCommand::TakeScreenshot:
        return kIconShot;
    case OverlayCommand::RestoreParty:
        return kIconHeal;
    case OverlayCommand::GrantMaxZenny:
        return kIconZenny;
    default:
        return kIconDefault;
    }
}

ui::Color4 RadialLabelColor(const theme::UiTheme& ui_theme, bool disabled, bool lit)
{
    if (disabled)
    {
        return ui_theme.text_muted;
    }
    return lit ? ui_theme.accent : ui_theme.text_primary;
}

void DrawGameRadialCard(const ui::Canvas& c, const OverlayState& ov, ui::Vec2 center, float radius,
                        int index, bool hot, const theme::UiTheme& ui_theme)
{
    constexpr float kSpokeAlpha = 0.55F;
    constexpr float kCardAlpha = 0.96F;
    constexpr float kDisabledIconAlpha = 0.45F;
    constexpr float kCursorPadPx = 2.0F;
    const OverlayCommandInfo& wedge = ResolveRadialSlot(ov, index);
    const bool disabled = ov.cfg.vanilla && CommandDisabledInVanilla(wedge.id);
    const bool lit = hot && !disabled;
    const int px = ui::GamePixelScale(c);
    const auto sf = static_cast<float>(px);
    const float font_px = 12.0F * sf;
    const float sector = kTwoPi / static_cast<float>(kRadialCount);
    const float angle = -kHalfPi + (static_cast<float>(index) * sector);
    const float card_w = std::clamp(radius * 0.90F, 92.0F * sf, 148.0F * sf);
    const float card_h = std::clamp(radius * 0.36F, 40.0F * sf, 56.0F * sf);
    const float ring_r = radius * 0.80F;
    const float mx = std::floor(center.x + (std::cos(angle) * ring_r));
    const float my = std::floor(center.y + (std::sin(angle) * ring_r));
    c.Line(center, {mx, my}, ui::Color(lit ? ui_theme.accent : ui_theme.border, kSpokeAlpha), sf);
    const ui::Rect card{mx - (card_w * kRadialHalf), my - (card_h * kRadialHalf),
                        mx + (card_w * kRadialHalf), my + (card_h * kRadialHalf)};
    ui::DrawGameSubBox(c, card, ui_theme, kCardAlpha, lit, false);
    const float icon_x = card.x0 + (6.0F * sf);
    const float icon_y = card.y0 + ((card.H() - (16.0F * sf)) * kRadialHalf);
    ui::DrawGameIcon16(c, {icon_x, icon_y}, RadialCommandIcon16(wedge.id), px, ui_theme,
                       disabled ? kDisabledIconAlpha : 1.0F);
    const float tx = icon_x + (20.0F * sf);
    const float avail_w = std::max(1.0F, card.x1 - tx - (5.0F * sf));
    const std::string label = ui::FitUiText(c, wedge.label, font_px, avail_w, ui_theme, true);
    const std::string badge = disabled ? std::string{} : RadialBadgeText(ov, index);
    const ui::Vec2 lt = ui::MeasureUiText(c, label, font_px, ui_theme, true);
    const float sub_f =
        card.H() >= font_px * 3.0F ? font_px : (static_cast<float>(std::max(1, px - 1)) * 12.0F);
    const float ty = badge.empty() ? (card.y0 + ((card.H() - lt.y) * kRadialHalf))
                                   : (card.y0 + ((card.H() - lt.y - sub_f) * kRadialHalf));
    ui::DrawUiText(c, {tx, ty}, font_px, RadialLabelColor(ui_theme, disabled, lit), 1.0F, label,
                   ui_theme, true, lit);
    if (!badge.empty())
    {
        const std::string fit_b = ui::FitUiText(c, badge, sub_f, avail_w, ui_theme);
        ui::DrawUiText(c, {tx, ty + lt.y}, sub_f,
                       badge.starts_with("ON") ? ui_theme.accent : ui_theme.text_secondary, 1.0F,
                       fit_b, ui_theme);
    }
    if (lit)
    {
        ui::DrawCursorSprite(c, {card.x0 + (kCursorPadPx * sf), my}, font_px, ui_theme, 1.0F);
        c.Note(ui::ProbeKind::Region, "focus", card);
    }
    c.Note(ui::ProbeKind::Label, label, ui::Rect{tx, ty, tx + lt.x, ty + lt.y});
}

void DrawGameRadialHub(const ui::Canvas& c, const OverlayState& ov, ui::Vec2 center, float inner,
                       int hovered, const theme::UiTheme& ui_theme)
{
    constexpr float kHubAlpha = 0.98F;
    constexpr float kHubGapPx = 2.0F;
    const int px = ui::GamePixelScale(c);
    const auto sf = static_cast<float>(px);
    const float font_px = 12.0F * sf;
    const float hw = std::max(inner * 0.92F, 52.0F * sf);
    const float hh = std::max(inner * 0.56F, 28.0F * sf);
    const ui::Rect hub_r{std::floor(center.x - hw), std::floor(center.y - hh),
                         std::floor(center.x + hw), std::floor(center.y + hh)};
    ui::DrawGameSubBox(c, hub_r, ui_theme, kHubAlpha, false, true);
    const std::string hub =
        hovered >= 0 ? std::string(ResolveRadialSlot(ov, hovered).label) : std::string("Cancel");
    const std::string fit =
        ui::FitUiText(c, hub, font_px, std::max(1.0F, hub_r.W() - (12.0F * sf)), ui_theme, true);
    const ui::Vec2 ht = ui::MeasureUiText(c, fit, font_px, ui_theme, true);
    const std::string sub = ov.cfg.vanilla ? "Vanilla" : std::format("Slot {}", ov.active_slot);
    const float sub_f =
        hub_r.H() >= font_px * 3.0F ? font_px : (static_cast<float>(std::max(1, px - 1)) * 12.0F);
    const ui::Vec2 st = ui::MeasureUiText(c, sub, sub_f, ui_theme);
    const float total_h = ht.y + st.y + (kHubGapPx * sf);
    const float y0 = hub_r.y0 + ((hub_r.H() - total_h) * kRadialHalf);
    ui::DrawUiText(c, {center.x - (ht.x * kRadialHalf), y0}, font_px, ui_theme.accent, 1.0F, fit,
                   ui_theme, true);
    ui::DrawUiText(c, {center.x - (st.x * kRadialHalf), y0 + ht.y + (kHubGapPx * sf)}, sub_f,
                   ui_theme.text_secondary, 1.0F, sub, ui_theme);
}

void StepRadialInput(OverlayState& ov, ui::Vec2 center, float inner, float outer,
                     const ui::InputState& in)
{
    StepRadialSlotCycle(ov);
    if (StepRadialDirection(ov))
    {
        return;
    }
    if (!ov.radial.origin_set)
    {
        ov.radial.origin_set = true;
        ov.radial.mouse_origin = in.mouse_pos;
    }
    const bool moved =
        in.mouse_pos.x != ov.radial.mouse_origin.x || in.mouse_pos.y != ov.radial.mouse_origin.y;
    const ui::Vec2 stick = RadialStick(ActivePadState());
    const bool stick_active =
        (stick.x * stick.x) + (stick.y * stick.y) >= kRadialStickThreshold * kRadialStickThreshold;
    if (stick_active || moved)
    {
        ov.radial.hovered = PickRadial(center, inner, outer, stick, in.mouse_pos, moved);
    }
}

void DrawRadialBadge(const ui::Canvas& c, std::string_view badge, ui::Vec2 center, float mid,
                     float lr, float bottom_y, float sub_f, const theme::UiTheme& ui_theme)
{
    if (badge.empty())
    {
        return;
    }
    const float bw = ui::MeasurePillBadge(c, badge, sub_f);
    const bool is_on = badge.starts_with("ON");
    const ui::Color4 bg = is_on ? ui_theme.accent : ui_theme.rail;
    ui::Color4 fg = ui_theme.text_secondary;
    if (is_on)
    {
        fg = ui_theme.backdrop;
    }
    else if (badge == "Empty")
    {
        fg = ui_theme.text_muted;
    }
    ui::DrawPillBadge(c, {center.x + (std::cos(mid) * lr) - (bw * kRadialHalf), bottom_y}, badge,
                      sub_f, bg, fg, 1.0F);
}

void DrawRadialSector(const ui::Canvas& c, const OverlayState& ov, ui::Vec2 center, float inner,
                      float outer, int index, bool hot, float font_px,
                      const theme::UiTheme& ui_theme)
{
    const OverlayCommandInfo& wedge = ResolveRadialSlot(ov, index);
    const bool disabled = ov.cfg.vanilla && CommandDisabledInVanilla(wedge.id);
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
    const bool lit = hot && !disabled;
    c.ConcavePolyFilled(poly, ui::Color(lit ? ui_theme.card_active : ui_theme.card));
    c.Polyline(poly, ui::Color(lit ? ui_theme.accent : ui_theme.border),
               lit ? c.Px(kRadialHotBorderPx) : 1.0F, true);
    const float mid = a0 + (sector * kRadialHalf);
    const float lr = (inner + outer) * kRadialHalf;
    const std::string label =
        c.Fit(wedge.label, font_px, (outer - inner) * kRadialLabelWidthRatio, true);
    const ui::Vec2 t = c.Measure(label, font_px, true);
    const std::string badge = disabled ? std::string{} : RadialBadgeText(ov, index);
    const float sub_f = font_px * kRadialSubFontRatio;
    const float y_off = badge.empty() ? 0.0F : -(sub_f * kRadialHalf);
    const ui::Vec2 p(center.x + (std::cos(mid) * lr) - (t.x * kRadialHalf),
                     center.y + (std::sin(mid) * lr) - (t.y * kRadialHalf) + y_off);
    c.Text(p, font_px, ui::Color(RadialLabelColor(ui_theme, disabled, lit)), label, true);
    const ui::Rect lbl_rect{p.x, p.y, p.x + t.x, p.y + t.y};
    c.Note(ui::ProbeKind::Label, label, lbl_rect);
    if (lit)
    {
        c.Note(ui::ProbeKind::Region, "focus", lbl_rect);
    }
    DrawRadialBadge(c, badge, center, mid, lr, p.y + t.y, sub_f, ui_theme);
}

void DrawRadialHub(const ui::Canvas& c, const OverlayState& ov, ui::Vec2 center, float inner,
                   int hovered, float font_px, const theme::UiTheme& ui_theme)
{
    c.CircleFilled(center, inner - c.Px(kRadialHubInsetPx), ui::Color(ui_theme.rail));
    const std::string hub =
        hovered >= 0 ? std::string(ResolveRadialSlot(ov, hovered).label) : std::string("Cancel");
    const float hub_font = font_px * kRadialHubFontRatio;
    const std::string fit = c.Fit(hub, hub_font, inner * kRadialHubWidthRatio, true);
    const ui::Vec2 ht = c.Measure(fit, hub_font, true);
    const std::string sub = ov.cfg.vanilla ? "Vanilla" : std::format("Slot {}", ov.active_slot);
    const float sub_font = font_px * kRadialSubFontRatio;
    const ui::Vec2 st = c.Measure(sub, sub_font);
    constexpr float kHubSubGapFrac = 0.2F;
    c.Text(ui::Vec2(center.x - (ht.x * kRadialHalf), center.y - ht.y), hub_font,
           ui::Color(ui_theme.accent), fit, true);
    c.Text(ui::Vec2(center.x - (st.x * kRadialHalf), center.y + (sub_font * kHubSubGapFrac)),
           sub_font, ui::Color(ui_theme.text_secondary), sub);
}

#if BOF3_FEATURE_FAST_FORWARD
void NotifyFastForwardChange(const OverlayState& ov, bool toggle_mode)
{
    SyncEffectiveAudio();
    SyncEffectiveVsync();
    if (toggle_mode)
    {
        PushToast(ov.fast_forward_active
                      ? FormatFastForwardLabel(ov.cfg.settings->fast_forward_speed)
                      : "Normal Speed",
                  ActiveTheme().accent);
    }
}
#endif

void DrawRadialLegend(const ui::Canvas& c, const OverlayState& ov, ui::Vec2 center, float outer,
                      float hint_y, float hint_h, float font_px, const theme::UiTheme& ui_theme)
{
    const float hint_f = font_px * kRadialHubFontRatio;
    const float max_w = std::max(outer * 2.0F, c.Frame().size.x - (c.Px(kRadialMarginXPx) * 2.0F));
    const ui::Rect measure_area{0.0F, hint_y, max_w, hint_y + hint_h};
    const ui::Rect measured = ui::DrawHints(c, measure_area, hint_f, ui::kRadialHints, ov.bindings,
                                            ActiveDevice(), false, &ui_theme);
    if (measured.Empty())
    {
        return;
    }
    constexpr float kLegendPadXEm = 0.85F;
    constexpr float kLegendPadYEm = 0.35F;
    constexpr float kLegendAlpha = 0.92F;
    const float pad_x = hint_f * kLegendPadXEm;
    const float pad_y = hint_f * kLegendPadYEm;
    const float plate_w = measured.W() + (pad_x * 2.0F);
    const float plate_h = measured.H() + (pad_y * 2.0F);
    const ui::Rect plate{center.x - (plate_w * kRadialHalf), hint_y,
                         center.x + (plate_w * kRadialHalf), hint_y + plate_h};
    ui::DrawThemedPanel(c, plate, ui_theme, kLegendAlpha, hint_f * kRadialHalf);
    c.Note(ui::ProbeKind::Region, "radial-legend", plate);
    const ui::Rect inner{plate.x0 + pad_x, plate.y0 + pad_y, plate.x1 - pad_x + 1.0F,
                         plate.y1 - pad_y};
    ui::DrawHints(c, inner, hint_f, ui::kRadialHints, ov.bindings, ActiveDevice(), true, &ui_theme);
}

} // namespace

void DrawRadialMode()
{
    OverlayState& ov = Ov();
    if (ov.active_backend == nullptr)
    {
        return;
    }
    EnsureSkinAtlasLoaded();
    const theme::UiTheme ui_theme = ActiveTheme();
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
    StepRadialInput(ov, center, inner, outer, in);

    c.Fill(frame.Window(), ui::Color(ui_theme.backdrop, kRadialBackdropAlpha));
    c.Note(ui::ProbeKind::Region, "radial",
           ui::Rect{center.x - outer, center.y - outer, center.x + outer, center.y + outer});
    if (ui_theme.HasGameStyle())
    {
        for (int i = 0; i < kRadialCount; ++i)
        {
            DrawGameRadialCard(c, ov, center, outer, i, ov.radial.hovered == i, ui_theme);
        }
        DrawGameRadialHub(c, ov, center, inner, ov.radial.hovered, ui_theme);
    }
    else
    {
        for (int i = 0; i < kRadialCount; ++i)
        {
            DrawRadialSector(c, ov, center, inner, outer, i, ov.radial.hovered == i, f, ui_theme);
        }
        DrawRadialHub(c, ov, center, inner, ov.radial.hovered, f, ui_theme);
    }
    const float hint_y = center.y + outer + c.Px(kRadialHintGapPx);
    DrawRadialLegend(c, ov, center, outer, hint_y, hint_h, f, ui_theme);
    if (in.mouse_left_clicked && ov.radial.hovered >= 0)
    {
        ExecuteRadialSelection(ov.radial.hovered);
    }
}

std::span<const OverlayCommandInfo> OverlayCommandCatalog() noexcept
{
    return kCommandInfos;
}

const OverlayCommandInfo* FindOverlayCommand(std::string_view name) noexcept
{
    for (const OverlayCommandInfo& info : kCommandInfos)
    {
        if (info.name == name)
        {
            return &info;
        }
    }
    return nullptr;
}

bool CommandDisabledInVanilla(OverlayCommand cmd) noexcept
{
    const CommandSpec* spec = FindCommandSpec(cmd);
    return spec != nullptr && spec->info.vanilla_disabled;
}

void DispatchCommand(OverlayCommand cmd)
{
    const CommandSpec* spec = FindCommandSpec(cmd);
    if (spec == nullptr)
    {
        return;
    }
    if (Ov().cfg.vanilla && spec->info.vanilla_disabled)
    {
        return;
    }
    spec->run();
}

void HandleHotkeys(const RouterOutput& router)
{
    if (Ov().rebind.active)
    {
        return;
    }
    for (const HotkeyCommand& hk : kHotkeyCommands)
    {
        if (ActionHit(router.shell_triggers, hk.action))
        {
            DispatchCommand(hk.cmd);
            if (hk.exclusive)
            {
                return;
            }
        }
    }
}

void UpdateFastForward(const RouterOutput& router)
{
#if BOF3_FEATURE_FAST_FORWARD
    OverlayState& ov = Ov();
    if (ov.cfg.settings == nullptr || ov.cfg.vanilla || ov.mode != OverlayMode::Hidden)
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
#else
    (void)router;
#endif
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

} // namespace engine::overlay_detail
