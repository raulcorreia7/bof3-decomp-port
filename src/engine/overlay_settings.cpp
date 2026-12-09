#include "psx/host_platform.h"
#include "psx/video.h"

#include "engine/cheats.h"
#include "engine/keybindings.h"
#include "engine/options.h"
#include "engine/overlay_internal.h"
#include "engine/overlay_views.h"
#include "engine/ui_fonts.h"
#include "engine/ui_nav.h"
#include "engine/ui_theme.h"
#include "machine.h"
#include <SDL3/SDL_misc.h>
#include <imgui.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <filesystem>
#include <format>
#include <string>
#include <string_view>

namespace engine::overlay_detail
{
namespace
{
constexpr float kMaxContentWidth = 920.0F;
constexpr float kCompactTopBarHeight = 52.0F;
constexpr float kCompactTopPadX = 12.0F;
constexpr float kCompactTopPadY = 8.0F;
constexpr float kCompactTopBtnH = 34.0F;
constexpr float kRailWidth = 236.0F;
constexpr float kNavBtnHeight = 40.0F;
constexpr float kContentPadX = 28.0F;
constexpr float kContentPadY = 22.0F;
constexpr float kRailPadX = 16.0F;
constexpr float kRailPadY = 20.0F;
constexpr float kModalWidth = 420.0F;
constexpr float kMinVisibleAlpha = 0.01F;
constexpr float kSystemCardPad = 16.0F;
constexpr float kSystemCardRounding = 12.0F;
constexpr float kSectionGap = 6.0F;
constexpr float kModalGap = 12.0F;

constexpr std::array<const char*, static_cast<std::size_t>(OverlayTab::Count)> kTabNames = {
    "Resume Game", "Saves", "Video", "Audio", "Gameplay", "Cheats", "Controls & System",
};

void ExecuteSoftReset()
{
    OverlayState& ov = Ov();
    if (ov.cfg.machine == nullptr || ov.cfg.disc == nullptr)
    {
        return;
    }
    if (ov.cfg.machine->SoftReset(*ov.cfg.disc))
    {
        ov.rewind.Clear();
        ov.last_rewind_vsync = 0;
        ov.confirm_reset_open = false;
        CloseAllMenus();
        PushToast("Game Soft Reset", theme::kAccent);
    }
    else
    {
        PushToast("Soft Reset failed", theme::kDanger);
    }
}

void OpenConfigFolder()
{
    const OverlayState& ov = Ov();
    const std::filesystem::path dir =
        !ov.cfg.settings_file.empty() ? ov.cfg.settings_file.parent_path() : ov.cfg.save_dir;
    if (dir.empty())
    {
        return;
    }
    const std::string url = "file://" + dir.string();
    if (!SDL_OpenURL(url.c_str()))
    {
        PushToast("Could not open config folder", theme::kDanger);
    }
}

void ResetAllToVanillaDefaults()
{
    OverlayState& ov = Ov();
    if (ov.cfg.settings != nullptr)
    {
        const std::filesystem::path saved_disc = ov.cfg.settings->disc;
        *ov.cfg.settings = Settings{};
        ov.cfg.settings->disc = saved_disc;
        if (ov.cfg.cheats != nullptr)
        {
            ov.cfg.cheats->SetSettings(ov.cfg.settings->cheats);
        }
        SaveCurrentSettings();
    }
    ov.bindings = DefaultKeybindings();
    ov.rebind.Cancel();
    SaveCurrentKeybindings();
    PushToast("Reset to vanilla defaults", theme::kAccent);
}

void DrawSessionActionButtons()
{
    OverlayState& ov = Ov();
    if (DrawSecondaryButton("Take PNG Screenshot (F12)"))
    {
        ov.pending_screenshot = true;
    }
    ImGui::SameLine();
    if (DrawSecondaryButton("Open Rewind Timeline (F4)"))
    {
        OpenRewindBar();
    }
    ImGui::SameLine();
    if (DrawSecondaryButton("Open Config Folder"))
    {
        OpenConfigFolder();
    }
    if (DrawSecondaryButton("Reset to Vanilla Defaults"))
    {
        ResetAllToVanillaDefaults();
    }
    ImGui::SameLine();
    if (DrawDangerButton("Soft Reset (Ctrl+R)"))
    {
        ov.confirm_reset_open = true;
    }
    ImGui::SameLine();
    if (DrawDangerButton("Exit Game"))
    {
        psx::RequestQuit();
    }
}

void DrawSessionActionsCard()
{
    const OverlayState& ov = Ov();
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(kSystemCardPad, kSystemCardPad));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, kSystemCardRounding);
    if (ImGui::BeginChild("##sys_actions", ImVec2(0.0F, 0.0F),
                          ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY |
                              ImGuiChildFlags_NavFlattened))
    {
        PushUiFont(ov.fonts.semibold);
        ImGui::TextColored(theme::kAccent, "SESSION & SYSTEM");
        PopUiFont(ov.fonts.semibold);
        ImGui::Dummy(ImVec2(0.0F, kSectionGap));
        DrawSessionActionButtons();
    }
    ImGui::EndChild();
    ImGui::PopStyleVar(2);
}

void DrawGameplayTab()
{
    OverlayState& ov = Ov();
    DrawSectionHeader(ov.fonts, "Gameplay",
                      "Fast-forward, rewind history, quality of life, and startup behavior.");
    if (ov.cfg.settings != nullptr &&
        DrawGameplaySettingsCard(ov.fonts, *ov.cfg.settings, &ov.metrics))
    {
        SaveCurrentSettings();
    }
}

void DrawResetConfirmModal()
{
    OverlayState& ov = Ov();
    if (!ov.confirm_reset_open)
    {
        return;
    }
    ImGui::OpenPopup("Confirm Soft Reset");
    const ImVec2 center = ImGui::GetMainViewport()->GetCenter();
    ImGui::SetNextWindowPos(center, ImGuiCond_Always, ImVec2(kHalf, kHalf));
    ImGui::SetNextWindowSize(ImVec2(kModalWidth, 0.0F), ImGuiCond_Always);
    if (ImGui::BeginPopupModal("Confirm Soft Reset", nullptr,
                               ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove))
    {
        const std::string_view title = (ov.cfg.game != nullptr && !ov.cfg.game->title.empty())
                                           ? ov.cfg.game->title
                                           : std::string_view("the game");
        const std::string msg =
            std::format("Restart {} from the beginning? Any unsaved progress since your last "
                        "memory card save or save state will be lost.",
                        title);
        ImGui::TextWrapped("%s", msg.c_str());
        ImGui::Dummy(ImVec2(0.0F, kModalGap));
        if (DrawDangerButton("Reset Now"))
        {
            ImGui::CloseCurrentPopup();
            ExecuteSoftReset();
        }
        ImGui::SameLine();
        if (DrawSecondaryButton("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape) ||
            ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight))
        {
            ov.confirm_reset_open = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}

void SelectOverlayTab(OverlayTab t)
{
    OverlayState& ov = Ov();
    if (t == OverlayTab::Resume)
    {
        CloseAllMenus();
        return;
    }
    if (ov.tab != t)
    {
        ov.tab = t;
        ov.focus_first_item = true;
    }
    if (t == OverlayTab::Saves)
    {
        RefreshSlotSummaries();
    }
}

void DrawRailTabButton(OverlayTab t, float height)
{
    const char* label = kTabNames[static_cast<std::size_t>(t)];
    if (DrawRailItem(label, Ov().tab == t, height))
    {
        SelectOverlayTab(t);
    }
}

void DrawCompactTopTabs(float scale)
{
    const OverlayState& ov = Ov();
    ImGui::PushStyleColor(ImGuiCol_ChildBg, theme::kRail);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,
                        ImVec2(kCompactTopPadX * scale, kCompactTopPadY * scale));
    if (ImGui::BeginChild("##top_tabs", ImVec2(0.0F, kCompactTopBarHeight * scale),
                          ImGuiChildFlags_Borders | ImGuiChildFlags_NavFlattened))
    {
        for (std::size_t i = 0; i < kTabNames.size(); ++i)
        {
            if (i > 0U)
            {
                ImGui::SameLine();
            }
            const auto t = static_cast<OverlayTab>(i);
            const bool active = (ov.tab == t);
            const bool hit =
                active ? DrawPrimaryButton(kTabNames[i], ImVec2(0.0F, kCompactTopBtnH * scale))
                       : DrawSecondaryButton(kTabNames[i], ImVec2(0.0F, kCompactTopBtnH * scale));
            if (hit)
            {
                SelectOverlayTab(t);
            }
        }
    }
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
}

void DrawSidebarRail(float scale)
{
    const OverlayState& ov = Ov();
    ImGui::PushStyleColor(ImGuiCol_ChildBg, theme::kRail);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(kRailPadX * scale, kRailPadY * scale));
    if (ImGui::BeginChild("##rail", ImVec2(kRailWidth * scale, 0.0F),
                          ImGuiChildFlags_Borders | ImGuiChildFlags_NavFlattened))
    {
        const std::string_view short_name =
            (ov.cfg.game != nullptr && !ov.cfg.game->short_name.empty()) ? ov.cfg.game->short_name
                                                                         : std::string_view("GAME");
        const std::string_view serial = (ov.cfg.game != nullptr && !ov.cfg.game->serial.empty())
                                            ? ov.cfg.game->serial
                                            : std::string_view("PSX");
        PushUiFont(ov.fonts.title);
        ImGui::TextColored(theme::kTextPrimary, "%.*s", static_cast<int>(short_name.size()),
                           short_name.data());
        PopUiFont(ov.fonts.title);
        ImGui::TextColored(theme::kTextSecondary, "%.*s  •  %ux Scale",
                           static_cast<int>(serial.size()), serial.data(),
                           psx::GetInternalResolution());
        DrawHairlineDivider();
        for (std::size_t i = 0; i < kTabNames.size(); ++i)
        {
            DrawRailTabButton(static_cast<OverlayTab>(i), kNavBtnHeight * scale);
        }
    }
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
}

void DrawSaveStatesTab()
{
    OverlayState& ov = Ov();
    int save_req = 0;
    int load_req = 0;
    int del_req = 0;
    DrawSaveStatesView(ov.fonts, ov.slots, ov.active_slot, save_req, load_req, del_req);
    if (save_req > 0)
    {
        DoSaveSlot(save_req);
    }
    if (load_req > 0)
    {
        DoLoadSlot(load_req);
    }
    if (del_req > 0)
    {
        DoDeleteSlot(del_req);
    }
}

void DrawControlsSystemTab()
{
    OverlayState& ov = Ov();
    bool reset_req = false;
    if (DrawControlsAndHelpView(ov.fonts, ov.bindings, ov.rebind, reset_req))
    {
        SaveCurrentKeybindings();
    }
    if (reset_req)
    {
        ov.bindings = DefaultKeybindings();
        ov.rebind.Cancel();
        SaveCurrentKeybindings();
        PushToast("Controls reset to defaults", theme::kAccent);
    }
    DrawSessionActionsCard();
    ImGui::Dummy(ImVec2(0.0F, kSectionGap));
    DrawPerformanceView(ov.fonts, ov.metrics);
}

void DrawCurrentTabBody()
{
    OverlayState& ov = Ov();
    switch (ov.tab)
    {
    case OverlayTab::Saves:
        DrawSaveStatesTab();
        break;
    case OverlayTab::Video:
        if (ov.cfg.settings != nullptr && DrawVideoSettingsView(ov.fonts, *ov.cfg.settings))
        {
            SaveCurrentSettings();
        }
        break;
    case OverlayTab::Audio:
        if (ov.cfg.settings != nullptr && DrawAudioSettingsView(ov.fonts, *ov.cfg.settings))
        {
            SaveCurrentSettings();
        }
        break;
    case OverlayTab::Gameplay:
        DrawGameplayTab();
        break;
    case OverlayTab::Cheats:
        if (ov.cfg.settings != nullptr &&
            DrawCheatsView(ov.fonts, ov.cfg.settings->cheats, ov.cfg.cheats))
        {
            SaveCurrentSettings();
        }
        break;
    case OverlayTab::ControlsSystem:
        DrawControlsSystemTab();
        break;
    case OverlayTab::Resume:
    case OverlayTab::Count:
        break;
    }
}

void DrawActiveTabContent(float scale)
{
    OverlayState& ov = Ov();
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,
                        ImVec2(kContentPadX * scale, kContentPadY * scale));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.0F, 0.0F, 0.0F, 0.0F));
    if (ImGui::BeginChild("##content", ImVec2(0.0F, 0.0F), ImGuiChildFlags_NavFlattened))
    {
        const float avail_w = ImGui::GetContentRegionAvail().x;
        const float col_w = std::min(avail_w, kMaxContentWidth * scale);
        if (avail_w > col_w)
        {
            ImGui::SetCursorPosX(ImGui::GetCursorPosX() + ((avail_w - col_w) * kHalf));
        }
        ImGui::BeginGroup();
        ImGui::PushItemWidth(col_w);
        if (ov.focus_first_item)
        {
            ImGui::SetKeyboardFocusHere();
            ov.focus_first_item = false;
        }
        DrawCurrentTabBody();
        ImGui::PopItemWidth();
        ImGui::EndGroup();
    }
    ImGui::EndChild();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
}

void DrawMainMenuPromptBar()
{
    const OverlayState& ov = Ov();
    if (ov.last_input_gamepad)
    {
        const std::array<PromptHint, 5> hints = {{
            {glyphs::kDpad, "Navigate"},
            {glyphs::kPsCross, "Confirm"},
            {glyphs::kPsCircle, "Back"},
            {glyphs::kPsL1, "Switch Tab"},
            {glyphs::kStart, "Resume"},
        }};
        DrawPromptBar(ov.fonts, hints);
        return;
    }
    const std::array<PromptHint, 4> hints = {{
        {"Arrows / WASD", "Navigate"},
        {"Enter", "Confirm"},
        {"Q / E", "Switch Tab"},
        {"Esc", "Resume"},
    }};
    DrawPromptBar(ov.fonts, hints);
}

void StepMenuTab(int delta)
{
    const OverlayState& ov = Ov();
    if (ov.confirm_reset_open)
    {
        return;
    }
    const int tab_count = static_cast<int>(OverlayTab::Count);
    const int cur = static_cast<int>(ov.tab);
    const auto target = static_cast<OverlayTab>((cur + delta + tab_count) % tab_count);
    const OverlayTab wrapped = (delta < 0) ? OverlayTab::ControlsSystem : OverlayTab::Saves;
    SelectOverlayTab(target == OverlayTab::Resume ? wrapped : target);
}

bool PadRising(const PadDeviceState& pad, PadToken token, bool& prev)
{
    const bool down = pad.buttons[static_cast<std::size_t>(token)];
    const bool hit = down && !prev;
    prev = down;
    return hit;
}

void HandleMenuCloseShortcuts(bool circle_hit, bool start_hit)
{
    OverlayState& ov = Ov();
    if (ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId) || ImGui::IsAnyItemActive())
    {
        return;
    }
    if (circle_hit)
    {
        if (ov.confirm_reset_open)
        {
            ov.confirm_reset_open = false;
        }
        else
        {
            CloseAllMenus();
        }
    }
    if (start_hit && !ov.confirm_reset_open)
    {
        CloseAllMenus();
    }
}

}

void DrawMainMenuShell()
{
    const OverlayState& ov = Ov();
    if (ov.menu_alpha <= kMinVisibleAlpha)
    {
        return;
    }
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    const float scale = ResponsiveUiScale(display);
    DrawBackdropVignette(ImGui::GetBackgroundDrawList(), display, ov.menu_alpha, false);

    ImGui::SetNextWindowPos(ImVec2(0.0F, 0.0F), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(display.x, std::max(1.0F, display.y - kFooterBarHeight)),
                             ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, ov.menu_alpha);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0F, 0.0F));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.0F, 0.0F, 0.0F, 0.0F));
    constexpr ImGuiWindowFlags kShellFlags =
        ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoBringToFrontOnFocus;
    if (ImGui::Begin("##engine_overlay_shell", nullptr, kShellFlags))
    {
        if (display.x < kCompactLayoutWidth)
        {
            DrawCompactTopTabs(scale);
            DrawActiveTabContent(scale);
        }
        else
        {
            DrawSidebarRail(scale);
            ImGui::SameLine(0.0F, 0.0F);
            DrawActiveTabContent(scale);
        }
        DrawResetConfirmModal();
    }
    ImGui::End();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);
    DrawMainMenuPromptBar();
}

void UpdateMenuGamepadShortcuts()
{
    OverlayState& ov = Ov();
    if (ov.mode != OverlayMode::MainMenu || ov.rebind.active)
    {
        return;
    }
    const PadDeviceState pad = ActivePadState();
    const bool circle_hit = PadRising(pad, PadToken::East, ov.prev_circle_down);
    const bool l1_hit = PadRising(pad, PadToken::LeftShoulder, ov.prev_l1_down);
    const bool r1_hit = PadRising(pad, PadToken::RightShoulder, ov.prev_r1_down);
    const bool start_hit = PadRising(pad, PadToken::Start, ov.prev_start_down);
    HandleMenuCloseShortcuts(circle_hit, start_hit);
    const bool prev_tab_hit = l1_hit || ImGui::IsKeyPressed(ImGuiKey_Q, false);
    const bool next_tab_hit = r1_hit || ImGui::IsKeyPressed(ImGuiKey_E, false);
    const int step =
        CImGuiNav::TabStepDelta(prev_tab_hit, next_tab_hit, ImGui::GetIO().WantTextInput);
    if (step != 0)
    {
        StepMenuTab(step);
    }
}

}
