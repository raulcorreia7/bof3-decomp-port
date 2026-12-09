#include "engine/audio_out.h"
#include "engine/cheats.h"
#include "engine/keybindings.h"
#include "engine/options.h"
#include "engine/saves.h"
#include "engine/settings_table.h"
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
#include <imgui.h>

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

ui::Row ChoiceRowForSetting(const SettingSpec* p, Settings& st)
{
    std::vector<std::string> opts;
    opts.reserve(p->choices.size());
    for (const ChoiceOption& c : p->choices)
    {
        opts.emplace_back(c.label);
    }
    return ui::Choice(
        std::string(p->label), std::move(opts),
        [&st, p]
        {
            return ChoiceIndexForValue(*p, p->get_int != nullptr ? p->get_int(st) : p->default_int);
        },
        [&st, p](int idx)
        {
            if (p->set_int != nullptr)
            {
                p->set_int(st, ChoiceValueForIndex(*p, idx));
            }
        });
}

ui::Row FloatRowForSetting(const SettingSpec* p, Settings& st)
{
    return ui::Slider(
        std::string(p->label), static_cast<int>(std::lround(p->float_min * kPercentF)),
        static_cast<int>(std::lround(p->float_max * kPercentF)),
        static_cast<int>(std::lround(p->float_step * kPercentF)), std::string(p->unit),
        [&st, p]
        {
            const float v = p->get_float != nullptr ? p->get_float(st) : p->default_float;
            return static_cast<int>(std::lround(v * kPercentF));
        },
        [&st, p](int v)
        {
            if (p->set_float != nullptr)
            {
                p->set_float(st, static_cast<float>(v) / kPercentF);
            }
        });
}

ui::Row BoolRowForSetting(const SettingSpec* p, Settings& st)
{
    return ui::Choice(
        std::string(p->label), {"Off", "On"},
        [&st, p] { return (p->get_bool != nullptr && p->get_bool(st)) ? 1 : 0; },
        [&st, p](int v)
        {
            if (p->set_bool != nullptr)
            {
                p->set_bool(st, v != 0);
            }
        });
}

ui::Row IntRowForSetting(const SettingSpec* p, Settings& st)
{
    return ui::Slider(
        std::string(p->label), p->int_min, p->int_max, p->int_step, std::string(p->unit),
        [&st, p] { return p->get_int != nullptr ? p->get_int(st) : p->default_int; },
        [&st, p](int v)
        {
            if (p->set_int != nullptr)
            {
                p->set_int(st, v);
            }
        });
}

ui::Row RowForSetting(const SettingSpec& spec, Settings& st)
{
    const SettingSpec* const p = &spec;
    if (spec.type == SettingType::Bool)
    {
        return BoolRowForSetting(p, st);
    }
    if (spec.type == SettingType::Choice)
    {
        return ChoiceRowForSetting(p, st);
    }
    if (spec.type == SettingType::IntRange)
    {
        return IntRowForSetting(p, st);
    }
    if (spec.type == SettingType::FloatRange)
    {
        return FloatRowForSetting(p, st);
    }
    return ui::Header(std::string(spec.label));
}

void AppendSettingRows(ui::Tab& t, Settings& st, SettingPage page, SettingTier tier)
{
    for (const SettingSpec& spec : SettingsTable())
    {
        if (spec.menu_page == page && spec.menu_tier == tier)
        {
            t.rows.push_back(RowForSetting(spec, st));
        }
    }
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
    AppendSettingRows(t, st, SettingPage::Game, SettingTier::Advanced);
    t.rows.push_back(ui::Action("Open Rewind Timeline",
                                []
                                {
                                    CloseAllMenus();
                                    OpenRewindBar();
                                }));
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
    AppendSettingRows(t, st, SettingPage::Game, SettingTier::Basic);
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
    AppendSettingRows(t, st, SettingPage::Display, SettingTier::Basic);
    t.rows.push_back(ui::Header("Advanced"));
    AppendSettingRows(t, st, SettingPage::Display, SettingTier::Advanced);
}

void AddSoundTab(Settings& st, ui::Tab& t)
{
    t.name = "Sound";
    AppendSettingRows(t, st, SettingPage::Sound, SettingTier::Basic);
    t.rows.push_back(ui::Header("Advanced"));
    AppendSettingRows(t, st, SettingPage::Sound, SettingTier::Advanced);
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
    AppendSettingRows(t, st, SettingPage::Controls, SettingTier::Basic);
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
    return ui::MakeFrame(ImGui::GetIO().DisplaySize,
                         ov.window != nullptr ? SDL_GetWindowDisplayScale(ov.window) : 1.0F,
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
    if (ov.menu_alpha <= kMinVisibleAlpha)
    {
        return;
    }
    const ui::Canvas canvas(ImGui::GetForegroundDrawList(), CurrentFrame(), ov.fonts);
    ui::Model model;
    BuildModel(ov, model);
    if (ov.mode == OverlayMode::MainMenu)
    {
        const ImGuiIO& io = ImGui::GetIO();
        const ui::Mouse mouse{io.MousePos, ImGui::IsMouseClicked(ImGuiMouseButton_Left),
                              io.MouseWheel};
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
