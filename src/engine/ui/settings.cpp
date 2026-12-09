#include "engine/audio_out.h"
#include "engine/cheats.h"
#include "engine/keybindings.h"
#include "engine/options.h"
#include "engine/saves.h"
#include "engine/ui/backend.h"
#include "engine/ui/canvas.h"
#include "engine/ui/internal.h"
#include "engine/ui/menu.h"
#include "engine/ui/prompts.h"
#include "engine/ui/theme.h"
#include "engine/ui/views.h"
#include "frontend/host.h"
#include "frontend/video_sdl3.h"
#include "machine/machine.h"
#include "platform/platform.h"
#include <SDL3/SDL_misc.h>
#include <SDL3/SDL_video.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <ctime>
#include <filesystem>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace engine::overlay_detail
{
namespace
{
constexpr float kMinVisibleAlpha = 0.01F;
constexpr int kPercent = 100;
constexpr float kPercentF = 100.0F;
constexpr int kPercentStep = 5;
constexpr int kStickMaxPercent = 95;
constexpr int kTriggerMinPercent = 5;
constexpr std::size_t kTimestampBufSize = 24U;
constexpr int kPresetFaithful = 0;
constexpr int kPresetSharp = 1;
constexpr int kPresetSmooth = 2;
constexpr int kPresetCrt = 3;
constexpr int kPresetCount = 4;
constexpr unsigned kScale1x = 1U;
constexpr unsigned kScale2x = 2U;
constexpr unsigned kScale4x = 4U;
constexpr int kPresentSharp = 0;
constexpr int kPresentNearest = 1;
constexpr int kPresentCrt = 2;
constexpr std::array<unsigned, 5> kFfSpeeds = {2U, 3U, 4U, 8U, kUncappedFastForwardSpeed};

void ExecuteSoftReset()
{
    OverlayState& ov = Ov();
    if (!ov.cfg.reset_machine)
    {
        return;
    }
    if (Machine* next = ov.cfg.reset_machine(); next != nullptr)
    {
        ov.cfg.machine = next;
        if (ov.cfg.audio != nullptr)
        {
            ov.cfg.audio->ArmSmoothRamp();
        }
        ov.rewind.Clear();
        ov.last_rewind_vsync = 0;
        ov.rewind_has_cancel = false;
        CloseAllMenus();
        PushToast("Game Soft Reset", theme::kAccent);
    }
    else
    {
        ov.cfg.machine = nullptr;
        PushToast("Soft Reset failed", theme::kDanger);
    }
}

void OpenConfigFolder()
{
    const OverlayState& ov = Ov();
    const std::filesystem::path dir =
        !ov.cfg.settings_file.empty() ? ov.cfg.settings_file.parent_path() : ov.cfg.save_dir;
    if (!dir.empty() && !SDL_OpenURL(("file://" + dir.string()).c_str()))
    {
        PushToast("Could not open config folder", theme::kDanger);
    }
}

void ResetBindings()
{
    OverlayState& ov = Ov();
    ov.bindings = DefaultKeybindings();
    ov.rebind.Cancel();
    SaveCurrentKeybindings();
    PushToast("Controls reset to defaults", theme::kAccent);
}

void ResetAllSettings()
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
    ResetBindings();
}

std::string SlotDetail(int slot)
{
    const SaveSlotSummary& s = Ov().slots[static_cast<std::size_t>(slot - 1)].summary;
    if (s.corrupted)
    {
        return "unreadable";
    }
    if (!s.occupied)
    {
        return "empty";
    }
    const auto t = static_cast<std::time_t>(s.timestamp_sec);
    std::tm tm_val{};
    (void)core::LocalTimePlatform(t, tm_val);
    std::array<char, kTimestampBufSize> buf{};
    (void)std::strftime(buf.data(), buf.size(), "%Y-%m-%d %H:%M", &tm_val);
    return buf.data();
}

int FastForwardIndex(unsigned speed)
{
    const auto* const it = std::ranges::find(kFfSpeeds, speed);
    return it == kFfSpeeds.end() ? 2 : static_cast<int>(it - kFfSpeeds.begin());
}

unsigned PresetInternalRes(int preset)
{
    if (preset == kPresetCrt)
    {
        return kScale2x;
    }
    if (preset == kPresetFaithful)
    {
        return kScale1x;
    }
    return kScale4x;
}

int PresetPresentShader(int preset)
{
    if (preset == kPresetCrt)
    {
        return kPresentCrt;
    }
    if (preset == kPresetFaithful)
    {
        return kPresentNearest;
    }
    return kPresentSharp;
}

void ApplyPreset(Settings& s, int preset)
{
    s.aspect_mode = 0;
    s.post_shader = 0;
    s.internal_res = PresetInternalRes(preset);
    s.linear_filter = preset == kPresetSmooth || preset == kPresetCrt;
    s.present_shader = PresetPresentShader(preset);
    s.tex_3d_filter = preset == kPresetSmooth ? 1 : 0;
    s.dither_mode = (preset == kPresetSharp || preset == kPresetSmooth) ? 1 : 0;
    s.color_24bit = preset == kPresetSharp || preset == kPresetSmooth;
}

int PresetOf(const Settings& s)
{
    for (int p = 0; p < kPresetCount; ++p)
    {
        Settings t = s;
        ApplyPreset(t, p);
        if (t.internal_res == s.internal_res && t.linear_filter == s.linear_filter &&
            t.present_shader == s.present_shader && t.tex_3d_filter == s.tex_3d_filter &&
            t.dither_mode == s.dither_mode && t.color_24bit == s.color_24bit &&
            t.post_shader == s.post_shader && t.aspect_mode == s.aspect_mode)
        {
            return p;
        }
    }
    return kPresetCount;
}

ui::Row PercentSlider(std::string label, float& v)
{
    return ui::Slider(
        std::move(label), 0, kPercent, kPercentStep, "%",
        [&v] { return static_cast<int>(std::lround(v * kPercentF)); },
        [&v](int p) { v = static_cast<float>(p) / kPercentF; });
}

ui::Row UnsignedChoice(std::string label, std::vector<std::string> options, unsigned& v)
{
    return ui::Choice(
        std::move(label), std::move(options), [&v] { return static_cast<int>(v); },
        [&v](int i) { v = static_cast<unsigned>(i); });
}

ui::Row IntChoice(std::string label, std::vector<std::string> options, int& v)
{
    return ui::Choice(
        std::move(label), std::move(options), [&v] { return v; }, [&v](int i) { v = i; });
}

std::string Humanize(std::string_view name)
{
    std::string out(name);
    std::ranges::replace(out, '_', ' ');
    if (!out.empty())
    {
        out[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(out[0])));
    }
    return out;
}

std::string BindingText(const Keybindings& b, std::size_t i, bool pad)
{
    std::string out;
    for (const std::string& spec : pad ? b.pad[i] : b.keys[i])
    {
        out += out.empty() ? "" : ", ";
        out += spec;
    }
    return out.empty() ? "Unbound" : out;
}

void AddGameAdvancedRows(OverlayState& ov, Settings& st, ui::Tab& t)
{
    t.rows.push_back(ui::Header("Advanced"));
    t.rows.push_back(ui::Action(
        "Delete State", [&ov] { DoDeleteSlot(ov.active_slot); }, {},
        "Delete the selected save state?"));
    t.rows.push_back(ui::Choice(
        "Fast-Forward Mode", {"Hold", "Toggle"}, [&st] { return st.fast_forward_toggle ? 1 : 0; },
        [&st](int i) { st.fast_forward_toggle = i == 1; }));
    t.rows.push_back(ui::Toggle("Mute During Fast-Forward", st.mute_fast_forward));
    t.rows.push_back(ui::Toggle("Rewind History", st.rewind_enabled));
    t.rows.push_back(ui::Action("Open Rewind Timeline",
                                []
                                {
                                    CloseAllMenus();
                                    OpenRewindBar();
                                }));
    const std::array<std::pair<const char*, int*>, 3> mults = {{
        {"EXP Multiplier", &st.cheats.exp_multiplier},
        {"Zenny Multiplier", &st.cheats.zenny_multiplier},
        {"Drop Rate Multiplier", &st.cheats.drop_rate_multiplier},
    }};
    for (const auto& [label, field] : mults)
    {
        t.rows.push_back(ui::Slider(
            label, kMinCheatMultiplier, kMaxCheatMultiplier, 1, "x", [field] { return *field; },
            [field](int v) { *field = v; }));
    }
    t.rows.push_back(ui::Action("Restore Party HP / AP",
                                [&ov]
                                {
                                    if (ov.cfg.cheats != nullptr)
                                    {
                                        ov.cfg.cheats->RequestRestoreParty();
                                    }
                                }));
    t.rows.push_back(ui::Action("Grant Max Zenny",
                                [&ov]
                                {
                                    if (ov.cfg.cheats != nullptr)
                                    {
                                        ov.cfg.cheats->RequestMaxZenny();
                                    }
                                }));
    t.rows.push_back(ui::Toggle("Suspend and Resume on Quit", st.suspend_on_quit));
    t.rows.push_back(ui::Toggle("Fast CD Loading", st.fast_cd_load));
    t.rows.push_back(ui::Toggle("Intro Fade-In", st.intro_fade));
    t.rows.push_back(ui::Action("Soft Reset", ExecuteSoftReset, {},
                                "Restart the game from the beginning? Unsaved progress is lost."));
    t.rows.push_back(ui::Action("Exit Game", [] { psx::RequestQuit(); }, {}, "Exit the game?"));
}

void AddGameTab(OverlayState& ov, Settings& st, ui::Tab& t)
{
    t.name = "Game";
    t.rows.push_back(ui::Action("Resume Game", [] { CloseAllMenus(); }));
    t.rows.push_back(ui::Choice(
        "State Slot", {"1", "2", "3", "4", "5", "6", "7", "8", "9", "10"},
        [&ov] { return ov.active_slot - 1; }, [&ov](int i) { ov.active_slot = i + 1; }));
    t.rows.push_back(ui::Action(
        "Save State", [&ov] { DoSaveSlot(ov.active_slot); },
        [&ov] { return SlotDetail(ov.active_slot); }));
    t.rows.push_back(ui::Action(
        "Load State", [&ov] { DoLoadSlot(ov.active_slot); },
        [&ov] { return SlotDetail(ov.active_slot); }));
    t.rows.push_back(ui::Choice(
        "Fast-Forward Speed", {"2x", "3x", "4x", "8x", "Max"},
        [&st] { return FastForwardIndex(st.fast_forward_speed); },
        [&st](int i) { st.fast_forward_speed = kFfSpeeds[static_cast<std::size_t>(i)]; }));
    t.rows.push_back(ui::Toggle("No Random Encounters", st.cheats.no_random_encounters));
    AddGameAdvancedRows(ov, st, t);
}

void AddDisplayTab(Settings& st, ui::Tab& t)
{
    t.name = "Display";
    t.rows.push_back(ui::Choice(
        "Look", {"Faithful", "Sharp", "Smooth", "CRT", "Custom"}, [&st] { return PresetOf(st); },
        [&st](int p)
        {
            if (p < kPresetCount)
            {
                ApplyPreset(st, p);
            }
        }));
    t.rows.push_back(UnsignedChoice("Internal Resolution",
                                    {"Auto", "1x", "2x", "3x", "4x", "5x", "6x", "7x", "8x"},
                                    st.internal_res));
    t.rows.push_back(IntChoice("Aspect Ratio", {"4:3", "Native", "Fill"}, st.aspect_mode));
    t.rows.push_back(ui::Toggle("Fullscreen", st.fullscreen));
    t.rows.push_back(
        IntChoice("Performance HUD", {"Off", "Simple", "Detailed"}, st.metrics_hud_mode));
    t.rows.push_back(ui::Header("Advanced"));
    t.rows.push_back(IntChoice("Present Shader",
                               {"Sharp Bilinear", "Nearest", "CRT Scanline", "LCD Grid"},
                               st.present_shader));
    t.rows.push_back(IntChoice("3D Texture Filter", {"Nearest", "Bilinear", "Sharp Bilinear"},
                               st.tex_3d_filter));
    t.rows.push_back(IntChoice("Dithering", {"Auto", "Off", "On"}, st.dither_mode));
    t.rows.push_back(ui::Toggle("24-bit Color", st.color_24bit));
    t.rows.push_back(
        IntChoice("Display Shader", {"Off", "Scanlines", "CRT", "LCD"}, st.post_shader));
    t.rows.push_back(ui::Toggle("Flash Reduction", st.flash_reduction));
    t.rows.push_back(IntChoice("VSync", {"Auto", "Off", "On"}, st.vsync_mode));
    t.rows.push_back(ui::Slider(
        "HUD Opacity", 0, kPercent, kPercentStep, "%", [&st] { return st.hud_opacity; },
        [&st](int v) { st.hud_opacity = v; }));
    t.rows.push_back(IntChoice(
        "HUD Position", {"Top Left", "Top Right", "Bottom Left", "Bottom Right"}, st.hud_corner));
    t.rows.push_back(ui::Toggle("Input Display", st.input_display));
}

void AddSoundTab(Settings& st, ui::Tab& t)
{
    t.name = "Sound";
    t.rows.push_back(PercentSlider("Master Volume", st.volume));
    t.rows.push_back(PercentSlider("Music Volume", st.music_volume));
    t.rows.push_back(PercentSlider("Effects Volume", st.sfx_volume));
    t.rows.push_back(ui::Toggle("Mute", st.muted));
    t.rows.push_back(ui::Header("Advanced"));
    t.rows.push_back(IntChoice("Latency Target",
                               {"Low (25 ms)", "Balanced (35 ms)", "Safe (50 ms)"},
                               st.audio_latency_mode));
    t.rows.push_back(ui::Toggle("Mute When Unfocused", st.mute_on_focus_loss));
    t.rows.push_back(ui::Toggle("Pause When Unfocused", st.pause_on_focus_loss));
}

ui::Row StickSlider(OverlayState& ov, std::string label, float& v, int lo)
{
    return ui::Slider(
        std::move(label), lo, kStickMaxPercent, kPercentStep, "%",
        [&v] { return static_cast<int>(std::lround(v * kPercentF)); },
        [&v, &ov](int p)
        {
            v = static_cast<float>(p) / kPercentF;
            ov.bindings_dirty = true;
        });
}

void AddControlsTab(OverlayState& ov, Settings& st, ui::Tab& t)
{
    t.name = "Controls";
    Keybindings& kb = ov.bindings;
    t.rows.push_back(
        IntChoice("Button Glyphs", {"Auto", "PlayStation", "Xbox", "Switch"}, st.glyph_style));
    t.rows.push_back(ui::Toggle("Turbo Confirm", st.turbo_confirm));
    t.rows.push_back(StickSlider(ov, "Stick Dead Zone", kb.sticks.left_deadzone, 0));
    t.rows.push_back(ui::Action("Reset Controls to Defaults", ResetBindings, {},
                                "Reset all key and button bindings to their defaults?"));
    t.rows.push_back(ui::Header("Advanced"));
    t.rows.push_back(StickSlider(ov, "Stick Diagonal Threshold", kb.sticks.left_diagonal, 0));
    t.rows.push_back(StickSlider(ov, "Camera Stick Dead Zone", kb.sticks.right_deadzone, 0));
    t.rows.push_back(
        StickSlider(ov, "Trigger Threshold", kb.sticks.trigger_threshold, kTriggerMinPercent));
    t.rows.push_back(ui::Action("Open Config Folder", OpenConfigFolder));
    t.rows.push_back(ui::Action("Reset All Settings", ResetAllSettings, {},
                                "Reset every setting and binding to the defaults?"));
    const bool pad = ov.last_input_gamepad;
    t.rows.push_back(ui::Header(pad ? "Gamepad Bindings (Confirm to change)"
                                    : "Keyboard Bindings (Confirm to change)"));
    for (const ActionSpec& spec : ActionRegistry())
    {
        const auto i = static_cast<std::size_t>(spec.action);
        t.rows.push_back(ui::Action(
            Humanize(spec.name), [&ov, spec, pad] { ov.rebind.Begin(spec.action, pad); },
            [&ov, &kb, i, spec, pad]
            {
                return ov.rebind.active && ov.rebind.action == spec.action
                           ? std::string("Press a button...")
                           : BindingText(kb, i, pad);
            }));
    }
}

void BuildModel(OverlayState& ov, ui::Model& m)
{
    static Settings s_fallback;
    Settings& st = ov.cfg.settings != nullptr ? *ov.cfg.settings : s_fallback;
    AddGameTab(ov, st, m[static_cast<std::size_t>(OverlayTab::Game)]);
    AddDisplayTab(st, m[static_cast<std::size_t>(OverlayTab::Display)]);
    AddSoundTab(st, m[static_cast<std::size_t>(OverlayTab::Sound)]);
    AddControlsTab(ov, st, m[static_cast<std::size_t>(OverlayTab::Controls)]);
}

void ApplyMenuChanges(OverlayState& ov)
{
    if (ov.cfg.cheats != nullptr && ov.cfg.settings != nullptr)
    {
        ov.cfg.cheats->SetSettings(ov.cfg.settings->cheats);
    }
    SaveCurrentSettings();
    if (std::exchange(ov.bindings_dirty, false))
    {
        SaveCurrentKeybindings();
    }
}

}

ui::Device ActiveDevice()
{
    const OverlayState& ov = Ov();
    if (!ov.last_input_gamepad)
    {
        return ui::Device::Keyboard;
    }
    constexpr std::array<ui::Device, 3> kForced = {ui::Device::PlayStation, ui::Device::Xbox,
                                                   ui::Device::Switch};
    const int style = ov.cfg.settings != nullptr ? ov.cfg.settings->glyph_style : 0;
    const int max_forced = static_cast<int>(kForced.size());
    return style >= 1 && style <= max_forced ? kForced[static_cast<std::size_t>(style - 1)]
                                             : ov.pad_device;
}

ui::UiFrame CurrentFrame()
{
    const OverlayState& ov = Ov();
    const psx::DisplayViewport vp = psx::GetDisplayViewport();
    const ui::Vec2 disp = ov.active_backend != nullptr
                              ? ov.active_backend->Input().display_size
                              : ui::Vec2{ui::kDefaultDisplayW, ui::kDefaultDisplayH};
    return ui::MakeFrame(disp, ov.window != nullptr ? SDL_GetWindowDisplayScale(ov.window) : 1.0F,
                         ui::Rect{static_cast<float>(vp.x), static_cast<float>(vp.y),
                                  static_cast<float>(vp.x + vp.w),
                                  static_cast<float>(vp.y + vp.h)});
}

void OpenSoftResetDialog()
{
    OverlayState& ov = Ov();
    OpenMenuOnTab(OverlayTab::Game);
    ov.menu.dialog = true;
    ov.menu.dialog_btn = 0;
    ov.menu.dialog_text = "Restart the game from the beginning? Unsaved progress is lost.";
    ov.menu.dialog_run = ExecuteSoftReset;
}

void DrawMainMenuShell()
{
    OverlayState& ov = Ov();
    if (ov.menu_alpha <= kMinVisibleAlpha || ov.active_backend == nullptr)
    {
        return;
    }
    const ui::Canvas canvas(ov.active_backend, CurrentFrame());
    ui::Model model;
    BuildModel(ov, model);
    if (ov.mode == OverlayMode::MainMenu)
    {
        const ui::InputState in = canvas.Input();
        const ui::Mouse mouse{in.mouse_pos, in.mouse_left_clicked, in.mouse_wheel};
        const ui::Result res = ui::Update(canvas, model, ov.menu, ov.nav_fired, mouse);
        if (res == ui::Result::Close)
        {
            CloseAllMenus();
        }
        else if (res == ui::Result::Changed)
        {
            ApplyMenuChanges(ov);
        }
    }
    ui::Draw(canvas, model, ov.menu, ActiveDevice(), ov.bindings, ov.menu_alpha,
             ov.cfg.game != nullptr ? ov.cfg.game->short_name : std::string_view("Menu"));
}

}
