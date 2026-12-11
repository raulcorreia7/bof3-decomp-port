#if BOF3_FEATURE_CHEATS
#include "engine/cheats.h"
#endif
#include "core/math.h"
#include "engine/keybindings.h"
#include "engine/options.h"
#include "engine/overlay.h"
#include "engine/saves.h"
#include "engine/settings_table.h"
#include "engine/ui/backend.h"
#include "engine/ui/canvas.h"
#include "engine/ui/internal.h"
#include "engine/ui/menu.h"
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
#include <string_view>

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

bool ActionHit(std::uint32_t mask, InputAction action) noexcept
{
    return (mask & (1U << static_cast<std::size_t>(action))) != 0U;
}

#if BOF3_FEATURE_FAST_FORWARD
std::string FormatFastForwardLabel(unsigned speed)
{
    return speed == kUncappedFastForwardSpeed ? std::string("Fast-Forward Max")
                                              : std::format("Fast-Forward {}x", speed);
}

void ToggleFastForward(OverlayState& ov)
{
    ov.fast_forward_toggled = !ov.fast_forward_active;
    ov.fast_forward_active = ov.fast_forward_toggled;
    SyncEffectiveAudio(ov);
    SyncEffectiveVsync(ov);
    PushToast(ov,
              ov.fast_forward_active && ov.cfg.settings != nullptr
                  ? FormatFastForwardLabel(ov.cfg.settings->fast_forward_speed)
                  : "Normal Speed",
              ActiveTheme(ov).accent);
}
#endif

#if BOF3_FEATURE_FAST_STORY
void ToggleFastStory(OverlayState& ov)
{
    if (ov.cfg.settings == nullptr)
    {
        return;
    }
    ov.cfg.settings->message_speed =
        ov.cfg.settings->message_speed == kInstantMessageSpeed ? 1 : kInstantMessageSpeed;
    SaveCurrentSettings(ov);
    PushToast(ov,
              ov.cfg.settings->message_speed == kInstantMessageSpeed ? "Fast Story ON"
                                                                     : "Fast Story OFF",
              ActiveTheme(ov).accent);
}
#endif

void ToggleMenuCommand(OverlayState& ov)
{
    if (ov.mode == OverlayMode::RewindBar)
    {
        CancelRewindBar(ov);
    }
    else if (ov.mode == OverlayMode::Radial)
    {
        ov.radial_latch.armed = false;
        CloseAllMenus(ov);
    }
    else if (ov.mode == OverlayMode::MainMenu && !ov.menu.dialog)
    {
        CloseAllMenus(ov);
    }
    else if (ov.mode != OverlayMode::MainMenu)
    {
        OpenMenuOnTab(ov, OverlayTab::Game);
    }
}

void StepActiveSlot(OverlayState& ov, int delta)
{
    ov.active_slot = ((ov.active_slot - 1 + delta + kSaveStateSlotCount) % kSaveStateSlotCount) + 1;
    PushToast(ov, std::format("Quick Slot {}", ov.active_slot), ActiveTheme(ov).accent);
}

#if BOF3_FEATURE_FAST_FORWARD
void CycleFastForwardSpeed(OverlayState& ov)
{
    const SettingSpec* spec = FindSetting("gameplay.fast_forward_speed");
    if (ov.cfg.settings == nullptr || spec == nullptr || spec->choices.empty())
    {
        return;
    }
    const int cur =
        ChoiceIndexForValue(*spec, static_cast<int>(ov.cfg.settings->fast_forward_speed));
    const auto next_val = static_cast<unsigned>(
        ChoiceValueForIndex(*spec, (cur + 1) % static_cast<int>(spec->choices.size())));
    ov.cfg.settings->fast_forward_speed = next_val;
    SaveCurrentSettings(ov);
    PushToast(ov, FormatFastForwardLabel(next_val), ActiveTheme(ov).accent);
}
#endif

#if BOF3_FEATURE_HUD
void CycleMetricsHudMode(OverlayState& ov)
{
    if (ov.cfg.settings == nullptr)
    {
        return;
    }
    ov.cfg.settings->metrics_hud_mode =
        (ov.cfg.settings->metrics_hud_mode + 1) % kMetricsHudModeCount;
    ov.cfg.settings->show_fps = ov.cfg.settings->metrics_hud_mode > 0;
    SaveCurrentSettings(ov);
    static constexpr std::array<const char*, kMetricsHudModeCount> kNames = {
        "Performance HUD: Off", "Performance HUD: Simple", "Performance HUD: Detailed"};
    PushToast(ov, kNames[static_cast<std::size_t>(ov.cfg.settings->metrics_hud_mode)],
              ActiveTheme(ov).accent);
}
#endif

#if BOF3_FEATURE_CHEATS
void ToggleNoEncountersCommand(OverlayState& ov)
{
    if (ov.cfg.settings == nullptr)
    {
        return;
    }
    ov.cfg.settings->cheats.no_random_encounters = !ov.cfg.settings->cheats.no_random_encounters;
    if (ov.cfg.cheats != nullptr)
    {
        ov.cfg.cheats->SetSettings(ov.cfg.settings->cheats);
    }
    SaveCurrentSettings(ov);
    PushToast(
        ov, ov.cfg.settings->cheats.no_random_encounters ? "No Encounters ON" : "No Encounters OFF",
        ActiveTheme(ov).accent);
}

void RunCheatAction(OverlayState& ov, void (CCheats::*fn)(), const char* msg)
{
    if (ov.cfg.cheats != nullptr)
    {
        (ov.cfg.cheats->*fn)();
        PushToast(ov, msg, ActiveTheme(ov).accent);
    }
}

void CycleCheatMult(OverlayState& ov, int CheatSettings::* field, std::string_view label)
{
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
    SaveCurrentSettings(ov);
    PushToast(ov, std::format("{} {}x", label, mult), ActiveTheme(ov).accent);
}
#endif

struct CommandSpec
{
    OverlayCommandInfo info;
    void (*run)(OverlayState&);
};

constexpr auto kCommandTable = std::to_array<CommandSpec>({
    {{OverlayCommand::Resume, "close", "Resume", false, false}, CloseAllMenus},
    {{OverlayCommand::OpenMenu, "menu", "Menu", false, true},
     [](OverlayState& ov) { OpenMenuOnTab(ov, OverlayTab::Game); }},
    {{OverlayCommand::ToggleMenu, "toggle_menu", "Menu", false, false}, ToggleMenuCommand},
    {{OverlayCommand::ToggleHelp, "help_tab", "Controls", false, false},
     [](OverlayState& ov)
     {
         if (ov.mode == OverlayMode::MainMenu &&
             ov.menu.tab == static_cast<int>(OverlayTab::Controls))
         {
             CloseAllMenus(ov);
         }
         else
         {
             OpenMenuOnTab(ov, OverlayTab::Controls);
         }
     }},
    {{OverlayCommand::ToggleQuickPause, "pause", "Pause", false, true},
     [](OverlayState& ov)
     {
         if (ov.mode == OverlayMode::QuickPause)
         {
             CloseAllMenus(ov);
         }
         else if (ov.mode == OverlayMode::Hidden)
         {
             SetMode(ov, OverlayMode::QuickPause);
         }
     }},
    {{OverlayCommand::SaveActiveSlot, "save", "Save State", true, true},
     [](OverlayState& ov) { DoSaveSlot(ov, ov.active_slot); }},
    {{OverlayCommand::LoadActiveSlot, "load", "Load State", true, true},
     [](OverlayState& ov) { DoLoadSlot(ov, ov.active_slot); }},
    {{OverlayCommand::PrevSlot, "prev_slot", "Prev Slot", true, false},
     [](OverlayState& ov) { StepActiveSlot(ov, -1); }},
    {{OverlayCommand::NextSlot, "next_slot", "Next Slot", true, false},
     [](OverlayState& ov) { StepActiveSlot(ov, 1); }},
#if BOF3_FEATURE_REWIND
    {{OverlayCommand::OpenRewind, "rewind", "Rewind", true, true},
     [](OverlayState& ov)
     {
         CloseAllMenus(ov);
         OpenRewindBar(ov);
     }},
    {{OverlayCommand::ToggleRewind, "toggle_rewind", "Rewind", true, false},
     [](OverlayState& ov)
     {
         if (ov.mode == OverlayMode::RewindBar)
         {
             CancelRewindBar(ov);
         }
         else
         {
             OpenRewindBar(ov);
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
     [](OverlayState& ov)
     {
         if (ov.cfg.settings != nullptr)
         {
             ov.cfg.settings->fullscreen = !frontend::IsFullscreen();
             SaveCurrentSettings(ov);
         }
     }},
#if BOF3_FEATURE_SCREENSHOT
    {{OverlayCommand::TakeScreenshot, "screenshot", "Screenshot", false, true},
     [](OverlayState& ov)
     {
         if (ov.mode != OverlayMode::Hidden)
         {
             CloseAllMenus(ov);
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
    {{OverlayCommand::RestoreParty, "heal_party", "Heal Party", true, true},
     [](OverlayState& ov)
     { RunCheatAction(ov, &CCheats::RequestRestoreParty, "Party HP / AP restored"); }},
    {{OverlayCommand::GrantMaxZenny, "max_zenny", "Max Zenny", true, true},
     [](OverlayState& ov) { RunCheatAction(ov, &CCheats::RequestMaxZenny, "Granted Max Zenny"); }},
    {{OverlayCommand::CycleExpMultiplier, "cycle_exp_multiplier", "EXP Mult", true, true},
     [](OverlayState& ov)
     { CycleCheatMult(ov, &CheatSettings::exp_multiplier, "EXP Multiplier"); }},
    {{OverlayCommand::CycleZennyMultiplier, "cycle_zenny_multiplier", "Zenny Mult", true, true},
     [](OverlayState& ov)
     { CycleCheatMult(ov, &CheatSettings::zenny_multiplier, "Zenny Multiplier"); }},
    {{OverlayCommand::CycleDropRateMultiplier, "cycle_drop_rate_multiplier", "Drop Mult", true,
      true},
     [](OverlayState& ov)
     { CycleCheatMult(ov, &CheatSettings::drop_rate_multiplier, "Drop Rate"); }},
#endif
    {{OverlayCommand::PromptSoftReset, "prompt_reset", "Soft Reset", false, false},
     OpenSoftResetDialog},
    {{OverlayCommand::SoftReset, "soft_reset", "Soft Reset", false, false}, ExecuteSoftReset},
    {{OverlayCommand::OpenConsole, "console", "Console", false, false}, OpenConsole},
    {{OverlayCommand::ExitGame, "quit", "Exit Game", false, false},
     [](OverlayState&) { frontend::RequestQuit(); }},
    {{OverlayCommand::ReturnToTitle, "return_to_title", "Return to Title", false, false},
     ExecuteReturnToTitle},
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

struct RadialSlot
{
    OverlayCommand command = OverlayCommand::Count;
    std::string_view label;
    const SettingSpec* setting = nullptr;
};

RadialSlot ResolveRadialSlot(const OverlayState& ov, int index) noexcept
{
    const auto idx = static_cast<std::size_t>(core::Clamp(index, 0, kRadialCount - 1));
    if (ov.cfg.settings != nullptr)
    {
        constexpr std::string_view kSettingPrefix = "setting:";
        const std::string_view id = ov.cfg.settings->radial_slots[idx];
        if (id.starts_with(kSettingPrefix))
        {
            const SettingSpec* spec = FindSetting(id.substr(kSettingPrefix.size()));
            if (spec != nullptr && IsRadialSetting(*spec))
            {
                return {OverlayCommand::Count, spec->label, spec};
            }
            return {OverlayCommand::Count, "Unavailable", nullptr};
        }
        if (const OverlayCommandInfo* found = FindOverlayCommand(id);
            found != nullptr && found->radial_assignable)
        {
            return {found->id, found->label, nullptr};
        }
    }
    if (const CommandSpec* fallback = FindCommandSpec(kDefaultRadialCommands[idx]);
        fallback != nullptr)
    {
        return {fallback->info.id, fallback->info.label, nullptr};
    }
    return {kCommandInfos[0].id, kCommandInfos[0].label, nullptr};
}

bool RadialSlotDisabled(const OverlayState& ov, const RadialSlot& slot) noexcept
{
    if (slot.setting != nullptr)
    {
        return ov.cfg.vanilla && slot.setting->vanilla_off;
    }
    return slot.command == OverlayCommand::Count ||
           (ov.cfg.vanilla && CommandDisabledInVanilla(slot.command));
}

void ExecuteRadialSelection(OverlayState& ov, int index)
{
    const RadialSlot slot = ResolveRadialSlot(ov, index);
    CloseAllMenus(ov);
    if (index < 0 || index >= kRadialCount || slot.setting != nullptr)
    {
        return;
    }
    DispatchCommand(ov, slot.command);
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
    const float sector = kTwoPi / static_cast<float>(kRadialCount);
    const float shifted = std::fmod(angle + kHalfPi + (sector * kRadialHalf) + kTwoPi, kTwoPi);
    return static_cast<int>(shifted / sector) % kRadialCount;
}

std::string FastForwardBadge(const OverlayState& ov)
{
    constexpr unsigned kDefaultFastForwardSpeed = 4U;
    if (!ov.fast_forward_active)
    {
        return {};
    }
    const unsigned spd =
        ov.cfg.settings != nullptr ? ov.cfg.settings->fast_forward_speed : kDefaultFastForwardSpeed;
    return spd == kUncappedFastForwardSpeed ? "ON Max" : std::format("ON {}x", spd);
}

#if BOF3_FEATURE_CHEATS
std::string CheatMultiplierBadge(OverlayCommand cmd, const Settings* s)
{
    if (s == nullptr)
    {
        return {};
    }
    if (cmd == OverlayCommand::CycleExpMultiplier)
    {
        return std::format("{}x", s->cheats.exp_multiplier);
    }
    if (cmd == OverlayCommand::CycleZennyMultiplier)
    {
        return std::format("{}x", s->cheats.zenny_multiplier);
    }
    return std::format("{}x", s->cheats.drop_rate_multiplier);
}
#endif

std::string SettingBadgeText(const OverlayState& ov, const RadialSlot& slot)
{
    if (ov.cfg.settings == nullptr)
    {
        return {};
    }
    const ui::Row row = MakeSettingRow(*slot.setting, *ov.cfg.settings);
    return row.get != nullptr ? row.ValueText(row.get()) : std::string{};
}

std::string CommandBadgeText(const OverlayState& ov, OverlayCommand cmd)
{
    switch (cmd)
    {
    case OverlayCommand::SaveActiveSlot:
    case OverlayCommand::LoadActiveSlot:
        return ov.slots[static_cast<std::size_t>(ov.active_slot - 1)].summary.occupied
                   ? std::format("Slot {}", ov.active_slot)
                   : "Empty";
    case OverlayCommand::ToggleFastForward:
        return FastForwardBadge(ov);
#if BOF3_FEATURE_FAST_STORY
    case OverlayCommand::ToggleFastStory:
        return (ov.cfg.settings != nullptr &&
                ov.cfg.settings->message_speed == kInstantMessageSpeed)
                   ? "ON"
                   : "";
#endif
    case OverlayCommand::OpenRewind:
    {
        const float sec = RewindBufferedSeconds(ov);
        return sec > 0.0F ? std::format("{:.0f}s", sec) : "";
    }
#if BOF3_FEATURE_CHEATS
    case OverlayCommand::ToggleNoEncounters:
        return (ov.cfg.settings != nullptr && ov.cfg.settings->cheats.no_random_encounters) ? "ON"
                                                                                            : "";
    case OverlayCommand::CycleExpMultiplier:
    case OverlayCommand::CycleZennyMultiplier:
    case OverlayCommand::CycleDropRateMultiplier:
        return CheatMultiplierBadge(cmd, ov.cfg.settings);
#endif
    default:
        return {};
    }
}

std::string RadialBadgeText(const OverlayState& ov, int index)
{
    const RadialSlot slot = ResolveRadialSlot(ov, index);
    if (slot.setting != nullptr)
    {
        return SettingBadgeText(ov, slot);
    }
    return CommandBadgeText(ov, slot.command);
}

std::size_t RadialCommandIcon16(OverlayCommand cmd) noexcept
{
    struct IconEntry
    {
        OverlayCommand cmd;
        std::size_t icon;
    };

    static constexpr std::size_t kDefaultIcon = 9U;
    static constexpr std::array<IconEntry, 9> kIcons = {{
        {OverlayCommand::SaveActiveSlot, 12U},
        {OverlayCommand::LoadActiveSlot, 13U},
        {OverlayCommand::OpenRewind, 6U},
        {OverlayCommand::ToggleFastForward, 4U},
        {OverlayCommand::ToggleFastStory, 14U},
        {OverlayCommand::OpenMenu, 10U},
        {OverlayCommand::TakeScreenshot, 15U},
        {OverlayCommand::RestoreParty, 8U},
        {OverlayCommand::GrantMaxZenny, 16U},
    }};
    for (const IconEntry& e : kIcons)
    {
        if (e.cmd == cmd)
        {
            return e.icon;
        }
    }
    return kDefaultIcon;
}

ui::Color4 RadialLabelColor(const theme::UiTheme& ui_theme, bool disabled, bool lit) noexcept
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
    constexpr float kGlyphH = 12.0F;
    const RadialSlot wedge = ResolveRadialSlot(ov, index);
    const bool disabled = RadialSlotDisabled(ov, wedge);
    const bool lit = hot && !disabled;
    const int px = ui::GamePixelScale(c);
    const auto sf = static_cast<float>(px);
    const float font_px = kGlyphH * sf;
    const float angle =
        -kHalfPi + (static_cast<float>(index) * (kTwoPi / static_cast<float>(kRadialCount)));
    const float card_w = core::Clamp(radius * 0.90F, 92.0F * sf, 148.0F * sf);
    const float card_h = core::Clamp(radius * 0.36F, 40.0F * sf, 56.0F * sf);
    const float mx = std::floor(center.x + (std::cos(angle) * radius * 0.80F));
    const float my = std::floor(center.y + (std::sin(angle) * radius * 0.80F));
    c.Line(center, {mx, my}, ui::Color(lit ? ui_theme.accent : ui_theme.border, kSpokeAlpha), sf);
    const ui::Rect card{mx - (card_w * kRadialHalf), my - (card_h * kRadialHalf),
                        mx + (card_w * kRadialHalf), my + (card_h * kRadialHalf)};
    ui::DrawGameSubBox(c, card, ui_theme, kCardAlpha, lit, false);
    constexpr float kIcon16Px = 16.0F;
    const float icon_x = card.x0 + (6.0F * sf);
    ui::DrawGameIcon16(c, {icon_x, card.y0 + ((card.H() - (kIcon16Px * sf)) * kRadialHalf)},
                       RadialCommandIcon16(wedge.command), px, ui_theme,
                       disabled ? kDisabledIconAlpha : 1.0F);
    const float tx = icon_x + (20.0F * sf);
    const float avail_w = std::max(1.0F, card.x1 - tx - (5.0F * sf));
    const std::string label = ui::FitUiText(c, wedge.label, font_px, avail_w, ui_theme, true);
    const std::string badge = disabled ? std::string{} : RadialBadgeText(ov, index);
    const ui::Vec2 lt = ui::MeasureUiText(c, label, font_px, ui_theme, true);
    const float sub_f =
        card.H() >= font_px * 3.0F ? font_px : (static_cast<float>(std::max(1, px - 1)) * kGlyphH);
    const float ty = card.y0 + ((card.H() - lt.y - (badge.empty() ? 0.0F : sub_f)) * kRadialHalf);
    ui::DrawUiText(c, {tx, ty}, font_px, RadialLabelColor(ui_theme, disabled, lit), 1.0F, label,
                   ui_theme, true, lit);
    if (!badge.empty())
    {
        ui::DrawUiText(c, {tx, ty + lt.y}, sub_f,
                       badge.starts_with("ON") ? ui_theme.accent : ui_theme.text_secondary, 1.0F,
                       ui::FitUiText(c, badge, sub_f, avail_w, ui_theme), ui_theme);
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
    constexpr float kGlyphH = 12.0F;
    const int px = ui::GamePixelScale(c);
    const auto sf = static_cast<float>(px);
    const float font_px = kGlyphH * sf;
    const float hw = std::max(inner * 0.92F, 52.0F * sf);
    const float hh = std::max(inner * 0.56F, 28.0F * sf);
    const ui::Rect hub_r{std::floor(center.x - hw), std::floor(center.y - hh),
                         std::floor(center.x + hw), std::floor(center.y + hh)};
    ui::DrawGameSubBox(c, hub_r, ui_theme, kHubAlpha, false, true);
    const std::string hub =
        hovered >= 0 ? std::string(ResolveRadialSlot(ov, hovered).label) : std::string("Cancel");
    const std::string fit =
        ui::FitUiText(c, hub, font_px, std::max(1.0F, hub_r.W() - (kGlyphH * sf)), ui_theme, true);
    const ui::Vec2 ht = ui::MeasureUiText(c, fit, font_px, ui_theme, true);
    const std::string sub = ov.cfg.vanilla ? "Vanilla" : std::format("Slot {}", ov.active_slot);
    const float sub_f =
        hub_r.H() >= font_px * 3.0F ? font_px : (static_cast<float>(std::max(1, px - 1)) * kGlyphH);
    const ui::Vec2 st = ui::MeasureUiText(c, sub, sub_f, ui_theme);
    const float y0 = hub_r.y0 + ((hub_r.H() - (ht.y + st.y + (kHubGapPx * sf))) * kRadialHalf);
    ui::DrawUiText(c, {center.x - (ht.x * kRadialHalf), y0}, font_px, ui_theme.accent, 1.0F, fit,
                   ui_theme, true);
    ui::DrawUiText(c, {center.x - (st.x * kRadialHalf), y0 + ht.y + (kHubGapPx * sf)}, sub_f,
                   ui_theme.text_secondary, 1.0F, sub, ui_theme);
}

void AdjustRadialSetting(OverlayState& ov, const SettingSpec& spec, int direction)
{
    if (ov.cfg.settings == nullptr)
    {
        return;
    }
    ui::Row row = MakeSettingRow(spec, *ov.cfg.settings);
    if (row.get == nullptr || row.set == nullptr)
    {
        return;
    }
    const int current = row.get();
    const int steps = row.max - row.min + 1;
    if (steps <= 0)
    {
        return;
    }
    const int next = row.slider ? core::Clamp(current + (direction * row.step), row.min, row.max)
                                : row.min + ((current - row.min + direction + steps) % steps);
    if (next == current)
    {
        return;
    }
    row.set(next);
    SaveCurrentSettings(ov);
    PlayUiSfx(ov, machine::SkinSfxId::Toggle);
}

void CycleRadialActiveSlot(OverlayState& ov)
{
    if (ov.cfg.vanilla ||
        (ov.nav_fired & (ui::Bit(ui::NavKey::TabPrev) | ui::Bit(ui::NavKey::TabNext))) == 0U)
    {
        return;
    }
    const int dir = (ov.nav_fired & ui::Bit(ui::NavKey::TabPrev)) != 0U ? -1 : 1;
    ov.active_slot = ((ov.active_slot - 1 + dir + kSaveStateSlotCount) % kSaveStateSlotCount) + 1;
    PlayUiSfx(ov, machine::SkinSfxId::Toggle);
}

void StepRadialShoulder(OverlayState& ov)
{
    if (ov.radial.hovered < 0)
    {
        CycleRadialActiveSlot(ov);
        return;
    }
    const RadialSlot slot = ResolveRadialSlot(ov, ov.radial.hovered);
    if (slot.setting == nullptr)
    {
        CycleRadialActiveSlot(ov);
        return;
    }
    if (RadialSlotDisabled(ov, slot))
    {
        return;
    }
    if ((ov.nav_fired & ui::Bit(ui::NavKey::TabPrev)) != 0U)
    {
        AdjustRadialSetting(ov, *slot.setting, -1);
    }
    else if ((ov.nav_fired & ui::Bit(ui::NavKey::TabNext)) != 0U)
    {
        AdjustRadialSetting(ov, *slot.setting, 1);
    }
}

bool StepRadialDirection(OverlayState& ov)
{
    if ((ov.nav_fired & (ui::Bit(ui::NavKey::Left) | ui::Bit(ui::NavKey::Right))) == 0U)
    {
        return false;
    }
    const bool left = (ov.nav_fired & ui::Bit(ui::NavKey::Left)) != 0U;
    const int fallback = left ? kRadialCount : -1;
    const int base = ov.radial.hovered < 0 ? fallback : ov.radial.hovered;
    ov.radial.hovered = (base + (left ? kRadialCount - 1 : 1)) % kRadialCount;
    PlayUiSfx(ov, machine::SkinSfxId::Move);
    return true;
}

void StepRadialInput(OverlayState& ov, ui::Vec2 center, float inner, float outer,
                     const ui::InputState& in)
{
    if (StepRadialDirection(ov))
    {
        StepRadialShoulder(ov);
        return;
    }
    if (!ov.radial.origin_set)
    {
        ov.radial.origin_set = true;
        ov.radial.mouse_origin = in.mouse_pos;
    }
    const bool moved =
        in.mouse_pos.x != ov.radial.mouse_origin.x || in.mouse_pos.y != ov.radial.mouse_origin.y;
    const PadDeviceState pad = ActivePadState(ov);
    const auto len2 = [](float x, float y) { return (x * x) + (y * y); };
    const ui::Vec2 stick = len2(pad.right_x, pad.right_y) >= len2(pad.left_x, pad.left_y)
                               ? ui::Vec2{pad.right_x, pad.right_y}
                               : ui::Vec2{pad.left_x, pad.left_y};
    if (len2(stick.x, stick.y) >= kRadialStickThreshold * kRadialStickThreshold || moved)
    {
        ov.radial.hovered = PickRadial(center, inner, outer, stick, in.mouse_pos, moved);
    }
    StepRadialShoulder(ov);
}

void DrawRadialSectorBadge(const ui::Canvas& c, float cx, float y, std::string_view badge,
                           float sub_f, const theme::UiTheme& ui_theme)
{
    if (badge.empty())
    {
        return;
    }
    const bool is_on = badge.starts_with("ON");
    const ui::Color4 off_fg = badge == "Empty" ? ui_theme.text_muted : ui_theme.text_secondary;
    const ui::Color4 fg = is_on ? ui_theme.backdrop : off_fg;
    ui::DrawPillBadge(c, {cx - (ui::MeasurePillBadge(c, badge, sub_f) * kRadialHalf), y}, badge,
                      sub_f, is_on ? ui_theme.accent : ui_theme.rail, fg, 1.0F);
}

void DrawRadialSector(const ui::Canvas& c, const OverlayState& ov, ui::Vec2 center, float inner,
                      float outer, int index, bool hot, float font_px,
                      const theme::UiTheme& ui_theme)
{
    const RadialSlot wedge = ResolveRadialSlot(ov, index);
    const bool disabled = RadialSlotDisabled(ov, wedge);
    const float sector = kTwoPi / static_cast<float>(kRadialCount);
    const float a0 = -kHalfPi - (sector * kRadialHalf) + (static_cast<float>(index) * sector);
    constexpr std::size_t kPolyVerts = (static_cast<std::size_t>(kArcSegments) + 1U) * 2U;
    std::array<ui::Vec2, kPolyVerts> poly{};
    for (int s = 0; s <= kArcSegments; ++s)
    {
        const float a = a0 + (sector * static_cast<float>(s) / static_cast<float>(kArcSegments));
        poly[static_cast<std::size_t>(s)] = {center.x + (std::cos(a) * outer),
                                             center.y + (std::sin(a) * outer)};
        poly[(static_cast<std::size_t>(kArcSegments) * 2U) + 1U - static_cast<std::size_t>(s)] = {
            center.x + (std::cos(a) * inner), center.y + (std::sin(a) * inner)};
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
    const ui::Vec2 p(center.x + (std::cos(mid) * lr) - (t.x * kRadialHalf),
                     center.y + (std::sin(mid) * lr) - (t.y * kRadialHalf) -
                         (badge.empty() ? 0.0F : sub_f * kRadialHalf));
    c.Text(p, font_px, ui::Color(RadialLabelColor(ui_theme, disabled, lit)), label, true);
    const ui::Rect lbl_rect{p.x, p.y, p.x + t.x, p.y + t.y};
    c.Note(ui::ProbeKind::Label, label, lbl_rect);
    if (lit)
    {
        c.Note(ui::ProbeKind::Region, "focus", lbl_rect);
    }
    DrawRadialSectorBadge(c, center.x + (std::cos(mid) * lr), p.y + t.y, badge, sub_f, ui_theme);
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

void DrawRadialLegend(const ui::Canvas& c, const OverlayState& ov, ui::Vec2 center, float outer,
                      float hint_y, float hint_h, float font_px, const theme::UiTheme& ui_theme)
{
    const float hint_f = ui_theme.HasGameStyle() ? static_cast<float>(ui::GamePixelScale(c)) * 12.0F
                                                 : (font_px * kRadialHubFontRatio);
    const float max_w = std::max(outer * 2.0F, c.Frame().size.x - (c.Px(kRadialMarginXPx) * 2.0F));
    const ui::Device dev = ActiveDevice(ov);
    auto hints = ui::kRadialHints;
    if (ov.radial.hovered >= 0 && ResolveRadialSlot(ov, ov.radial.hovered).setting != nullptr)
    {
        hints[0].label = "Close";
        hints[1].label = "Adjust";
    }
    const ui::Rect measured = ui::DrawHints(c, ui::Rect{0.0F, hint_y, max_w, hint_y + hint_h},
                                            hint_f, hints, ov.bindings, dev, false, &ui_theme);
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
    if (ui_theme.HasGameStyle())
    {
        ui::DrawGameSubBox(c, plate, ui_theme, kLegendAlpha, false, true);
    }
    else
    {
        ui::DrawThemedPanel(c, plate, ui_theme, kLegendAlpha, hint_f * kRadialHalf);
    }
    c.Note(ui::ProbeKind::Region, "radial-legend", plate);
    ui::DrawHints(c,
                  {plate.x0 + pad_x, plate.y0 + pad_y, plate.x1 - pad_x + 1.0F, plate.y1 - pad_y},
                  hint_f, hints, ov.bindings, dev, true, &ui_theme);
}

void DrawRadialWheel(const ui::Canvas& c, const OverlayState& ov, ui::Vec2 center, float inner,
                     float outer, float font_px, const theme::UiTheme& ui_theme)
{
    for (int i = 0; i < kRadialCount; ++i)
    {
        if (ui_theme.HasGameStyle())
        {
            DrawGameRadialCard(c, ov, center, outer, i, ov.radial.hovered == i, ui_theme);
        }
        else
        {
            DrawRadialSector(c, ov, center, inner, outer, i, ov.radial.hovered == i, font_px,
                             ui_theme);
        }
    }
    if (ui_theme.HasGameStyle())
    {
        DrawGameRadialHub(c, ov, center, inner, ov.radial.hovered, ui_theme);
    }
    else
    {
        DrawRadialHub(c, ov, center, inner, ov.radial.hovered, font_px, ui_theme);
    }
}

}

void DrawRadialMode(OverlayState& ov)
{
    if (ov.active_backend == nullptr)
    {
        return;
    }
    EnsureSkinAtlasLoaded(ov);
    const theme::UiTheme ui_theme = ActiveTheme(ov);
    const ui::UiFrame frame = CurrentFrame(ov);
    const ui::Canvas c(ov.active_backend, frame);
    const ui::Vec2 center(frame.size.x * kRadialHalf, frame.size.y * kRadialHalf);
    const float f = c.Px(kRadialFontPx);
    const float hint_h = f * kRadialHintHeightRatio;
    const float outer =
        std::min({c.Px(kRadialOuterMaxPx), (frame.size.x * kRadialHalf) - c.Px(kRadialMarginXPx),
                  (frame.size.y * kRadialHalf) - hint_h - c.Px(kRadialMarginYPx)});
    const float inner = outer * kRadialInnerRatio;
    if ((ov.nav_fired & ui::Bit(ui::NavKey::Back)) != 0U)
    {
        ov.radial_latch.armed = false;
        CloseAllMenus(ov);
        return;
    }
    const ui::InputState in = c.Input();
    StepRadialInput(ov, center, inner, outer, in);
    c.Fill(frame.Window(), ui::Color(ui_theme.backdrop, kRadialBackdropAlpha));
    c.Note(ui::ProbeKind::Region, "radial",
           ui::Rect{center.x - outer, center.y - outer, center.x + outer, center.y + outer});
    DrawRadialWheel(c, ov, center, inner, outer, f, ui_theme);
    DrawRadialLegend(c, ov, center, outer, center.y + outer + c.Px(kRadialHintGapPx), hint_h, f,
                     ui_theme);
    if (in.mouse_left_clicked && ov.radial.hovered >= 0)
    {
        ExecuteRadialSelection(ov, ov.radial.hovered);
    }
}

bool IsRadialSetting(const SettingSpec& spec) noexcept
{
    if (spec.menu_page == SettingPage::None || spec.apply_mode != ApplyMode::Immediate)
    {
        return false;
    }
    switch (spec.type)
    {
    case SettingType::Bool:
        return spec.get_bool != nullptr && spec.set_bool != nullptr;
    case SettingType::Choice:
        return spec.choices.size() > 1U && spec.get_int != nullptr && spec.set_int != nullptr;
    case SettingType::IntRange:
        return spec.get_int != nullptr && spec.set_int != nullptr && spec.int_max > spec.int_min;
    case SettingType::FloatRange:
        return spec.get_float != nullptr && spec.set_float != nullptr &&
               spec.float_max > spec.float_min;
    case SettingType::String:
    case SettingType::Path:
        return false;
    }
    return false;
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

void DispatchCommand(OverlayState& ov, OverlayCommand cmd)
{
    const CommandSpec* spec = FindCommandSpec(cmd);
    if (spec == nullptr)
    {
        return;
    }
    if (ov.cfg.vanilla && spec->info.vanilla_disabled)
    {
        return;
    }
    spec->run(ov);
}

void HandleHotkeys(OverlayState& ov, const RouterOutput& router)
{
    if (ov.rebind.active)
    {
        return;
    }
    for (const HotkeyCommand& hk : kHotkeyCommands)
    {
        if (ActionHit(router.shell_triggers, hk.action))
        {
            DispatchCommand(ov, hk.cmd);
            if (hk.exclusive)
            {
                return;
            }
        }
    }
}

void UpdateFastForward(OverlayState& ov, const RouterOutput& router)
{
#if BOF3_FEATURE_FAST_FORWARD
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
    if (ov.fast_forward_active == prev_ff)
    {
        return;
    }
    SyncEffectiveAudio(ov);
    SyncEffectiveVsync(ov);
    if (toggle_mode)
    {
        PushToast(ov,
                  ov.fast_forward_active
                      ? FormatFastForwardLabel(ov.cfg.settings->fast_forward_speed)
                      : "Normal Speed",
                  ActiveTheme(ov).accent);
    }
#else
    (void)ov;
    (void)router;
#endif
}

void UpdateRadial(OverlayState& ov, const RouterOutput& router)
{
    RadialLatch& r = ov.radial_latch;
    if (!router.radial_held)
    {
        const bool release = ov.mode == OverlayMode::Radial;
        r = RadialLatch{};
        if (release)
        {
            ExecuteRadialSelection(ov, ov.radial.hovered);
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
        SetMode(ov, OverlayMode::Radial);
    }
}

void UpdateFastForwardAndRadial(OverlayState& ov, const RouterOutput& router)
{
    UpdateFastForward(ov, router);
    UpdateRadial(ov, router);
}

}
