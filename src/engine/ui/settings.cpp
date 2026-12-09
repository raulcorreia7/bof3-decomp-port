#include "psx/memcard.h"

#include "core/fs.h"
#include "core/log.h"
#include "engine/audio_out.h"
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
#include "engine/ui/console.h"
#include "engine/ui/internal.h"
#include "engine/ui/menu.h"
#include "engine/ui/prompts.h"
#include "engine/ui/theme.h"
#include "engine/ui/views.h"
#include "machine/machine.h"
#include "machine/ui_skin.h"
#include <SDL3/SDL_misc.h>
#include <SDL3/SDL_video.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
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
#if BOF3_FEATURE_VIDEO_FILTERS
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
constexpr int kPresentBilinear = 2;
constexpr int kPostNone = 0;
constexpr int kPostFxaa = 1;
constexpr int kPostCrt = 2;
constexpr int kAspectConsolePar = 4;
#endif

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
    PushToast("Controls reset to defaults", ActiveTheme().accent);
}

void ResetAllSettings()
{
    OverlayState& ov = Ov();
    if (ov.cfg.settings != nullptr)
    {
        const std::filesystem::path saved_disc = ov.cfg.settings->disc;
        *ov.cfg.settings = Settings{};
        ov.cfg.settings->disc = saved_disc;
#if BOF3_FEATURE_CHEATS
        if (ov.cfg.cheats != nullptr)
        {
            ov.cfg.cheats->SetSettings(ov.cfg.settings->cheats);
        }
#endif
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
    return FormatSlotTimestamp(s.timestamp_sec);
}

#if BOF3_FEATURE_VIDEO_FILTERS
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
    if (preset == kPresetFaithful)
    {
        return kPresentNearest;
    }
    return preset == kPresetSmooth ? kPresentBilinear : kPresentSharp;
}

int PresetPostFilter(int preset)
{
    if (preset == kPresetCrt)
    {
        return kPostCrt;
    }
    if (preset == kPresetSmooth)
    {
        return kPostFxaa;
    }
    return kPostNone;
}

void ApplyPreset(Settings& s, int preset)
{
    s.aspect_mode = preset == kPresetFaithful ? kAspectConsolePar : 0;
    s.internal_res = PresetInternalRes(preset);
    s.linear_filter = preset == kPresetSmooth || preset == kPresetCrt;
    s.present_shader = PresetPresentShader(preset);
    s.post_filter = PresetPostFilter(preset);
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
            t.present_shader == s.present_shader && t.post_filter == s.post_filter &&
            t.tex_3d_filter == s.tex_3d_filter && t.dither_mode == s.dither_mode &&
            t.color_24bit == s.color_24bit && t.aspect_mode == s.aspect_mode)
        {
            return p;
        }
    }
    return kPresetCount;
}
#endif

std::string BadgeForApplyMode(ApplyMode mode)
{
    if (mode == ApplyMode::Restart)
    {
        return "Restart";
    }
    if (mode == ApplyMode::OnQuit)
    {
        return "On quit";
    }
    return {};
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
        },
        std::string(p->help), BadgeForApplyMode(p->apply_mode));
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
        },
        std::string(p->help), BadgeForApplyMode(p->apply_mode));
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
        },
        std::string(p->help), BadgeForApplyMode(p->apply_mode));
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
        },
        std::string(p->help), BadgeForApplyMode(p->apply_mode));
}

std::vector<DynamicChoice> EffectiveDynamicChoices(const SettingSpec& spec, const Settings& st)
{
    std::vector<DynamicChoice> choices = ResolveDynamicChoices(spec);
    if (choices.empty())
    {
        choices.push_back({"", "Default"});
    }
    const std::string cur = spec.get_string != nullptr ? spec.get_string(st) : std::string{};
    const bool known =
        std::ranges::any_of(choices, [&](const DynamicChoice& c) { return c.config_name == cur; });
    if (!cur.empty() && !known)
    {
        choices.push_back({cur, cur + " (unavailable)"});
    }
    return choices;
}

int DynamicChoiceIndex(const std::vector<DynamicChoice>& choices, std::string_view val)
{
    const auto it =
        std::ranges::find_if(choices, [&](const DynamicChoice& c) { return c.config_name == val; });
    return it == choices.end() ? 0 : static_cast<int>(it - choices.begin());
}

ui::Row DynamicChoiceRowForSetting(const SettingSpec* p, Settings& st)
{
    const std::vector<DynamicChoice> choices = EffectiveDynamicChoices(*p, st);
    std::vector<std::string> labels;
    labels.reserve(choices.size());
    for (const DynamicChoice& c : choices)
    {
        labels.push_back(c.label);
    }
    return ui::Choice(
        std::string(p->label), std::move(labels),
        [&st, p, choices]()
        {
            const std::string val = p->get_string != nullptr ? p->get_string(st) : std::string{};
            return DynamicChoiceIndex(choices, val);
        },
        [&st, p, choices](int idx)
        {
            if (p->set_string != nullptr && idx >= 0 &&
                static_cast<std::size_t>(idx) < choices.size())
            {
                p->set_string(st, choices[static_cast<std::size_t>(idx)].config_name);
            }
        },
        std::string(p->help), BadgeForApplyMode(p->apply_mode));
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
    if (spec.type == SettingType::String && spec.has_dynamic_choices)
    {
        return DynamicChoiceRowForSetting(p, st);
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

void AppendSettingRows(std::vector<ui::Row>& rows, Settings& st, SettingPage page, SettingTier tier,
                       bool vanilla, bool skip_cheats = false)
{
    for (const SettingSpec& spec : SettingsTable())
    {
        if (spec.menu_page != page || spec.menu_tier != tier)
        {
            continue;
        }
        if (vanilla && spec.vanilla_off)
        {
            continue;
        }
        if (skip_cheats && spec.section == "cheats")
        {
            continue;
        }
        rows.push_back(RowForSetting(spec, st));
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

#if BOF3_FEATURE_CHEATS
std::string BoostersDetail(const CheatSettings& c)
{
    if (c.no_random_encounters || c.exp_multiplier > 1 || c.zenny_multiplier > 1 ||
        c.drop_rate_multiplier > 1)
    {
        return "Active";
    }
    return "Off";
}
#endif

void OpenSubView(OverlayState& ov, ui::SubViewKind kind)
{
    ov.menu.sub_view = kind;
    ov.menu.sub_focus = 0;
    ov.menu.sub_scroll = 0.0F;
    ov.menu.in_tabs = false;
}

void AddGameAdvancedRows(OverlayState& ov, Settings& st, ui::Tab& t, bool vanilla)
{
    if (!vanilla)
    {
#if BOF3_FEATURE_REWIND
        t.rows.push_back(ui::Action(
            "Rewind Timeline", [] { DispatchCommand(OverlayCommand::OpenRewind); }, {}, {},
            "Scrub backward through recent gameplay frames."));
#endif
        t.rows.push_back(ui::SubViewRow(
            "Memory Cards", [&ov] { OpenSubView(ov, ui::SubViewKind::MemoryCards); }, [&st]
            { return st.memcard_slot1.empty() ? std::string("card1.mcr") : st.memcard_slot1; },
            "Manage PS1 memory card images, slot assignment, copies, and deletion."));
    }
    AppendSettingRows(t.rows, st, SettingPage::Game, SettingTier::Advanced, vanilla, true);
#if BOF3_FEATURE_SCREENSHOT
    t.rows.push_back(ui::Action(
        "Screenshot", [] { DispatchCommand(OverlayCommand::TakeScreenshot); }, {}, {},
        "Capture a clean screenshot of the game viewport."));
#endif
    t.rows.push_back(ui::Action(
        "Soft Reset", [] { DispatchCommand(OverlayCommand::SoftReset); }, {},
        "Restart the game from the beginning? Unsaved progress is lost.",
        "Restart the emulated console from boot."));
    t.rows.push_back(ui::Action("Reset All Settings", ResetAllSettings, {},
                                "Reset every setting and binding to the defaults?",
                                "Restore all port settings and bindings to defaults."));
}

void AddGameTab(OverlayState& ov, Settings& st, ui::Tab& t)
{
    const bool vanilla = ov.cfg.vanilla;
    const auto tab_idx = static_cast<std::size_t>(OverlayTab::Game);
    t.name = "Game";
    t.help = "Resume play, save states, boosters, and session actions.";
    t.rows.clear();
    t.rows.push_back(ui::Action(
        "Resume", [] { DispatchCommand(OverlayCommand::Resume); }, {}, {},
        "Return immediately to the game."));
    if (!vanilla)
    {
        t.rows.push_back(ui::SubViewRow(
            "Save States", [&ov] { OpenSubView(ov, ui::SubViewKind::SaveStates); }, [&ov]
            { return std::format("Slot {} · {}", ov.active_slot, SlotDetail(ov.active_slot)); },
            "Open the 2x5 save-state grid to load, save, or delete slots."));
    }
    AppendSettingRows(t.rows, st, SettingPage::Game, SettingTier::Basic, vanilla, true);
#if BOF3_FEATURE_CHEATS
    if (!vanilla)
    {
        t.rows.push_back(ui::SubViewRow(
            "Boosters & Cheats", [&ov] { OpenSubView(ov, ui::SubViewKind::Boosters); },
            [&st] { return BoostersDetail(st.cheats); },
            "Optional gameplay multipliers, encounter toggle, and party recovery."));
    }
#endif
    const bool open = ov.menu.advanced_open[tab_idx];
    t.rows.push_back(ui::Expander(
        "Advanced", open,
        [&ov, tab_idx] { ov.menu.advanced_open[tab_idx] = !ov.menu.advanced_open[tab_idx]; },
        "Reveal rewind, CD speed, reset, and developer options."));
    if (open)
    {
        AddGameAdvancedRows(ov, st, t, vanilla);
    }
    t.rows.push_back(ui::Action(
        "Exit Game", [] { DispatchCommand(OverlayCommand::ExitGame); }, {}, "Exit the game?",
        "Close the port and return to the desktop."));
}

void AddDisplayTab(OverlayState& ov, Settings& st, ui::Tab& t)
{
    const bool vanilla = ov.cfg.vanilla;
    const auto tab_idx = static_cast<std::size_t>(OverlayTab::Display);
    t.name = "Display";
    t.help = "Resolution, aspect ratio, presentation look, and HUD.";
    t.rows.clear();
#if BOF3_FEATURE_VIDEO_FILTERS
    if (!vanilla)
    {
        t.rows.push_back(ui::Choice(
            "Look Preset", {"Faithful", "Sharp", "Smooth", "CRT", "Custom"},
            [&st] { return PresetOf(st); },
            [&st](int p)
            {
                if (p < kPresetCount)
                {
                    ApplyPreset(st, p);
                }
            },
            "Choose a curated visual preset or customize under Advanced."));
    }
#endif
    AppendSettingRows(t.rows, st, SettingPage::Display, SettingTier::Basic, vanilla);
    const bool open = ov.menu.advanced_open[tab_idx];
    t.rows.push_back(ui::Expander(
        "Advanced", open,
        [&ov, tab_idx] { ov.menu.advanced_open[tab_idx] = !ov.menu.advanced_open[tab_idx]; },
        "Fine-tune shaders, filtering, dithering, VSync, theme, and HUD."));
    if (open)
    {
        AppendSettingRows(t.rows, st, SettingPage::Display, SettingTier::Advanced, vanilla);
    }
}

void AddSoundTab(OverlayState& ov, Settings& st, ui::Tab& t)
{
    const bool vanilla = ov.cfg.vanilla;
    const auto tab_idx = static_cast<std::size_t>(OverlayTab::Sound);
    t.name = "Sound";
    t.help = "Volume sliders, mute toggle, latency, and focus audio behavior.";
    t.rows.clear();
    AppendSettingRows(t.rows, st, SettingPage::Sound, SettingTier::Basic, vanilla);
    const bool open = ov.menu.advanced_open[tab_idx];
    t.rows.push_back(ui::Expander(
        "Advanced", open,
        [&ov, tab_idx] { ov.menu.advanced_open[tab_idx] = !ov.menu.advanced_open[tab_idx]; },
        "Adjust audio latency, fast-forward mute, and focus behavior."));
    if (open)
    {
        AppendSettingRows(t.rows, st, SettingPage::Sound, SettingTier::Advanced, vanilla);
    }
}

ui::Row StickSlider(OverlayState& ov, std::string label, float& v, int lo, std::string help)
{
    return ui::Slider(
        std::move(label), lo, kStickMaxPercent, kPercentStep, "%",
        [&v] { return static_cast<int>(std::lround(v * kPercentF)); },
        [&v, &ov](int p)
        {
            v = static_cast<float>(p) / kPercentF;
            ov.bindings_dirty = true;
        },
        std::move(help));
}

void AddControlsTab(OverlayState& ov, Settings& st, ui::Tab& t)
{
    const bool vanilla = ov.cfg.vanilla;
    const auto tab_idx = static_cast<std::size_t>(OverlayTab::Controls);
    t.name = "Controls";
    t.help = "Button prompt style, pad/keyboard bindings, and stick tuning.";
    t.rows.clear();
    Keybindings& kb = ov.bindings;
    AppendSettingRows(t.rows, st, SettingPage::Controls, SettingTier::Basic, vanilla);
    t.rows.push_back(ui::SubViewRow(
        "Gamepad Bindings", [&ov] { OpenSubView(ov, ui::SubViewKind::GamepadBindings); },
        [] { return std::string("Customize"); }, "Remap gamepad buttons and chords."));
    t.rows.push_back(ui::SubViewRow(
        "Keyboard Bindings", [&ov] { OpenSubView(ov, ui::SubViewKind::KeyboardBindings); },
        [] { return std::string("Customize"); }, "Remap keyboard keys and shortcuts."));
    t.rows.push_back(ui::Action("Reset Controls", ResetBindings, {},
                                "Reset all key and button bindings to their defaults?",
                                "Restore default gamepad and keyboard bindings."));
    const bool open = ov.menu.advanced_open[tab_idx];
    t.rows.push_back(ui::Expander(
        "Advanced", open,
        [&ov, tab_idx] { ov.menu.advanced_open[tab_idx] = !ov.menu.advanced_open[tab_idx]; },
        "Tune analog stick dead zones, diagonals, and trigger thresholds."));
    if (open)
    {
        if (!vanilla)
        {
            t.rows.push_back(ui::SubViewRow(
                "Radial Menu Slots", [&ov] { OpenSubView(ov, ui::SubViewKind::RadialSlots); },
                [] { return std::string("Customize"); },
                "Assign quick commands and cheats to the 6 radial menu wedges."));
        }
        t.rows.push_back(StickSlider(ov, "Left Stick Dead Zone", kb.sticks.left_deadzone, 0,
                                     "Inner dead zone for movement stick input."));
        t.rows.push_back(StickSlider(ov, "Diagonal Threshold", kb.sticks.left_diagonal, 0,
                                     "Off-axis threshold for 8-way diagonal detection."));
        t.rows.push_back(StickSlider(ov, "Camera Stick Dead Zone", kb.sticks.right_deadzone, 0,
                                     "Inner dead zone for right-stick L1/R1 camera turn."));
        t.rows.push_back(StickSlider(ov, "Trigger Threshold", kb.sticks.trigger_threshold,
                                     kTriggerMinPercent, "Press depth required to trigger L2/R2."));
    }
}

void AddDeveloperTab(OverlayState& ov, Settings& st, ui::Tab& t)
{
    t.name = "Developer";
    t.help = "Debug console, log verbosity, VRAM inspection, and diagnostics.";
    t.rows.clear();
    t.rows.push_back(ui::Action(
        "Open Console (~)", [] { DispatchCommand(OverlayCommand::OpenConsole); }, {}, {},
        "Open the live log and command console."));
    static constexpr std::array<const char*, 4> kLogNames = {"error", "warn", "info", "debug"};
    t.rows.push_back(ui::Choice(
        "Log Level", {"Error", "Warn", "Info", "Debug"},
        [] { return static_cast<int>(core::Log::GetLevel()); },
        [&st](int idx)
        {
            const auto lvl = static_cast<core::LogLevel>(std::clamp(idx, 0, 3));
            core::Log::SetLevel(lvl);
            st.log_level = kLogNames[static_cast<std::size_t>(lvl)];
        },
        "Set runtime log verbosity immediately."));
    AppendSettingRows(t.rows, st, SettingPage::Developer, SettingTier::Basic, false);
    t.rows.push_back(ui::Action("Open Config Folder", OpenConfigFolder, {}, {},
                                "Open the folder containing bof3.toml and saves."));
    t.rows.push_back(ui::Action(
        "Run Diagnostics",
        [&ov]
        {
            OpenConsole();
            ui::ExecuteConsoleCommand(ov.console, "status", ov);
        },
        {}, {}, "Open console and print current runtime diagnostic status."));
}

void BuildSaveStatesSubView(OverlayState& ov, ui::Model& m)
{
    for (std::size_t i = 0U; i < ui::kSaveGridSlots; ++i)
    {
        const SaveSlotCard& card = ov.slots[i];
        m.save_grid[i] = ui::SaveGridSlot{
            .slot = static_cast<int>(i) + 1,
            .occupied = card.summary.occupied,
            .corrupted = card.summary.corrupted,
            .timestamp = SlotDetail(static_cast<int>(i) + 1),
            .thumbnail = card.texture,
        };
    }
    m.save_grid_run = [&ov](int slot, int action)
    {
        ov.active_slot = slot;
        if (action == 0)
        {
            DoLoadSlot(slot);
        }
        else if (action == 1)
        {
            DoSaveSlot(slot);
        }
        else
        {
            DoDeleteSlot(slot);
        }
    };
}

#if BOF3_FEATURE_CHEATS
void BuildBoostersSubView(Settings& st, ui::Model& m)
{
    m.sub_title = "Boosters & Cheats";
    for (const SettingSpec& spec : SettingsTable())
    {
        if (spec.section == "cheats")
        {
            m.sub_rows.push_back(RowForSetting(spec, st));
        }
    }
    m.sub_rows.push_back(ui::Action(
        "Restore Party HP / AP", [] { DispatchCommand(OverlayCommand::RestoreParty); }, {}, {},
        "Refill active party members' HP and AP immediately."));
    m.sub_rows.push_back(ui::Action(
        "Grant Max Zenny", [] { DispatchCommand(OverlayCommand::GrantMaxZenny); }, {}, {},
        "Set party Zenny to the maximum value."));
}
#endif

struct MemCardEntry
{
    std::string name;
    int used_blocks = 0;
    bool exists = false;
};

int CountUsedCardBlocks(const std::filesystem::path& path)
{
    const auto bytes = core::ReadFileBytes(path);
    if (!bytes || !psx::IsMemCardImage(*bytes))
    {
        return 0;
    }
    int used = 0;
    for (int slot = 1; std::cmp_less_equal(slot, psx::kMemCardSlotCount); ++slot)
    {
        if (psx::IsMemCardSlotOccupied(*bytes, slot))
        {
            ++used;
        }
    }
    return used;
}

void AppendUniqueName(std::vector<std::string>& names, std::string name)
{
    if (!name.empty() && std::ranges::find(names, name) == names.end())
    {
        names.push_back(std::move(name));
    }
}

void CollectDiskCardNames(const std::filesystem::path& dir, std::vector<std::string>& names)
{
    std::error_code ec;
    if (dir.empty() || !std::filesystem::is_directory(dir, ec))
    {
        return;
    }
    for (const auto& entry : std::filesystem::directory_iterator(dir, ec))
    {
        if (entry.is_regular_file(ec) && entry.path().extension() == ".mcr")
        {
            AppendUniqueName(names, entry.path().filename().generic_string());
        }
    }
}

std::vector<MemCardEntry> ListMemoryCardImages(const std::filesystem::path& dir, const Settings& st)
{
    std::vector<std::string> names;
    AppendUniqueName(names, st.memcard_slot1.empty() ? "card1.mcr" : st.memcard_slot1);
    AppendUniqueName(names, st.memcard_slot2.empty() ? "card2.mcr" : st.memcard_slot2);
    CollectDiskCardNames(dir, names);
    std::ranges::sort(names);
    std::error_code ec;
    std::vector<MemCardEntry> out;
    out.reserve(names.size());
    for (std::string& name : names)
    {
        const std::filesystem::path full = dir.empty() ? std::filesystem::path{} : (dir / name);
        const bool exists = !full.empty() && std::filesystem::exists(full, ec);
        out.push_back({std::move(name), exists ? CountUsedCardBlocks(full) : 0, exists});
    }
    return out;
}

std::string NextFreeCardName(const std::filesystem::path& dir, std::string_view stem,
                             std::string_view slot1 = {}, std::string_view slot2 = {})
{
    std::error_code ec;
    constexpr int kMaxCards = 99;
    for (int i = 1; i <= kMaxCards; ++i)
    {
        const std::string candidate = std::format("{}{}.mcr", stem, i);
        if (candidate == slot1 || candidate == slot2)
        {
            continue;
        }
        if (dir.empty() || !std::filesystem::exists(dir / candidate, ec))
        {
            return candidate;
        }
    }
    return std::format("{}_new.mcr", stem);
}

void WriteCardImage(const std::filesystem::path& dir, const std::string& name,
                    std::span<const std::uint8_t> data, const std::string& ok_msg,
                    const std::string& fail_msg)
{
    const bool ok = core::WriteFileAtomic(dir / name, data);
    PushToast(ok ? ok_msg : fail_msg, ok ? ActiveTheme().accent : theme::kDanger);
}

void CreateBlankCardImage(const std::filesystem::path& dir, const Settings& st)
{
    if (dir.empty())
    {
        PushToast("Memory card directory unavailable", theme::kDanger);
        return;
    }
    const std::string name = NextFreeCardName(dir, "card", st.memcard_slot1, st.memcard_slot2);
    std::vector<std::uint8_t> blank;
    psx::FormatBlankMemCard(blank);
    WriteCardImage(dir, name, blank, std::format("Created {}", name),
                   std::format("Failed to create {}", name));
}

void CopyCardImage(const std::filesystem::path& dir, const std::string& src_name)
{
    if (dir.empty())
    {
        PushToast("Memory card directory unavailable", theme::kDanger);
        return;
    }
    const std::string stem = std::filesystem::path(src_name).stem().generic_string();
    const std::string dst_name = NextFreeCardName(dir, stem + "_copy");
    std::vector<std::uint8_t> data;
    if (const auto bytes = core::ReadFileBytes(dir / src_name))
    {
        data = *bytes;
    }
    else
    {
        psx::FormatBlankMemCard(data);
    }
    WriteCardImage(dir, dst_name, data, std::format("Copied {} -> {}", src_name, dst_name),
                   std::format("Failed to copy {}", src_name));
}

void DeleteCardImage(const std::filesystem::path& dir, Settings& st, const std::string& name)
{
    if (dir.empty())
    {
        return;
    }
    std::error_code ec;
    if (!std::filesystem::remove(dir / name, ec))
    {
        PushToast(std::format("Could not delete {}", name), theme::kDanger);
        return;
    }
    if (st.memcard_slot1 == name)
    {
        st.memcard_slot1 = "card1.mcr";
    }
    if (st.memcard_slot2 == name)
    {
        st.memcard_slot2 = "card2.mcr";
    }
    SaveCurrentSettings();
    PushToast(std::format("Deleted {}", name), ActiveTheme().accent);
}

ui::Row CardSlotPickerRow(std::string label, std::string& slot_field,
                          const std::vector<MemCardEntry>& cards, std::string help)
{
    std::vector<std::string> labels;
    std::vector<std::string> names;
    labels.reserve(cards.size());
    names.reserve(cards.size());
    for (const MemCardEntry& card : cards)
    {
        labels.push_back(std::format("{} ({}/15)", card.name, card.used_blocks));
        names.push_back(card.name);
    }
    return ui::Choice(
        std::move(label), std::move(labels),
        [&slot_field, names]()
        {
            for (std::size_t i = 0U; i < names.size(); ++i)
            {
                if (names[i] == slot_field)
                {
                    return static_cast<int>(i);
                }
            }
            return 0;
        },
        [&slot_field, names](int idx)
        {
            if (idx >= 0 && static_cast<std::size_t>(idx) < names.size())
            {
                slot_field = names[static_cast<std::size_t>(idx)];
            }
        },
        std::move(help));
}

void BuildMemoryCardsSubView(OverlayState& ov, Settings& st, ui::Model& m)
{
    m.sub_title = "Memory Cards";
    const std::filesystem::path dir = !ov.cfg.save_dir.empty() ? ov.cfg.save_dir : OverlayDataDir();
    const std::vector<MemCardEntry> cards = ListMemoryCardImages(dir, st);
    m.sub_rows.push_back(CardSlotPickerRow("Slot 1 Card", st.memcard_slot1, cards,
                                           "Active PS1 memory card image in Slot 1."));
    m.sub_rows.push_back(CardSlotPickerRow("Slot 2 Card", st.memcard_slot2, cards,
                                           "Active PS1 memory card image in Slot 2."));
    m.sub_rows.push_back(ui::Action(
        "Create New Card", [dir, &st] { CreateBlankCardImage(dir, st); }, {}, {},
        "Create a new formatted 128 KB PS1 memory card image."));
    std::string slot1 = st.memcard_slot1.empty() ? "card1.mcr" : st.memcard_slot1;
    std::string slot2 = st.memcard_slot2.empty() ? "card2.mcr" : st.memcard_slot2;
    m.sub_rows.push_back(ui::Action(
        "Copy Slot 1 Card", [dir, slot1] { CopyCardImage(dir, slot1); },
        [slot1]() { return std::string(slot1); }, std::format("Create a backup copy of {}?", slot1),
        "Duplicate the Slot 1 memory card image."));
    m.sub_rows.push_back(ui::Action(
        "Copy Slot 2 Card", [dir, slot2] { CopyCardImage(dir, slot2); },
        [slot2]() { return std::string(slot2); }, std::format("Create a backup copy of {}?", slot2),
        "Duplicate the Slot 2 memory card image."));
    m.sub_rows.push_back(ui::Header("Card Images"));
    for (const MemCardEntry& card : cards)
    {
        if (!card.exists)
        {
            continue;
        }
        const std::string name = card.name;
        std::string detail = std::format("{}/15 blocks", card.used_blocks);
        m.sub_rows.push_back(ui::Action(
            std::format("Delete {}", name), [dir, &st, name] { DeleteCardImage(dir, st, name); },
            [detail]() { return std::string(detail); },
            std::format("Delete memory card '{}'? All saves on it will be lost.", name),
            "Remove this memory card file from disk."));
    }
}

void BuildRadialSlotsSubView(Settings& st, ui::Model& m)
{
    m.sub_title = "Radial Menu Slots";
    for (const SettingSpec& spec : SettingsTable())
    {
        if (spec.section == "radial")
        {
            m.sub_rows.push_back(RowForSetting(spec, st));
        }
    }
}

void BuildBindingsSubView(OverlayState& ov, bool pad, ui::Model& m)
{
    m.sub_title = pad ? "Gamepad Bindings" : "Keyboard Bindings";
    Keybindings& kb = ov.bindings;
    for (const ActionSpec& spec : ActionRegistry())
    {
        const auto i = static_cast<std::size_t>(spec.action);
        m.sub_rows.push_back(ui::Action(
            Humanize(spec.name), [&ov, spec, pad] { ov.rebind.Begin(spec.action, pad); },
            [&ov, &kb, i, spec, pad]
            {
                return ov.rebind.active && ov.rebind.action == spec.action
                           ? std::string("Press a button...")
                           : BindingText(kb, i, pad);
            },
            {}, "Press Confirm, then press the desired button or chord."));
    }
}

void BuildSubView(OverlayState& ov, Settings& st, ui::Model& m)
{
    m.sub_title.clear();
    m.sub_rows.clear();
    if (ov.menu.sub_view == ui::SubViewKind::SaveStates)
    {
        BuildSaveStatesSubView(ov, m);
    }
#if BOF3_FEATURE_CHEATS
    else if (ov.menu.sub_view == ui::SubViewKind::Boosters)
    {
        BuildBoostersSubView(st, m);
    }
#endif
    else if (ov.menu.sub_view == ui::SubViewKind::GamepadBindings ||
             ov.menu.sub_view == ui::SubViewKind::KeyboardBindings)
    {
        BuildBindingsSubView(ov, ov.menu.sub_view == ui::SubViewKind::GamepadBindings, m);
    }
    else if (ov.menu.sub_view == ui::SubViewKind::MemoryCards)
    {
        BuildMemoryCardsSubView(ov, st, m);
    }
    else if (ov.menu.sub_view == ui::SubViewKind::RadialSlots)
    {
        BuildRadialSlotsSubView(st, m);
    }
}

} // namespace

void EnsureSkinAtlasLoaded()
{
    OverlayState& ov = Ov();
    if (ov.cfg.settings != nullptr && ov.cfg.settings->ui_style != 0)
    {
        if (ov.skin_atlas.Loaded())
        {
            ov.skin_atlas.Release(ov.active_backend);
        }
        return;
    }
    ov.skin_idle_sec = 0.0F;
    if (ov.skin_atlas.Loaded() || ov.skin_atlas.Attempted())
    {
        return;
    }
    const std::filesystem::path exe_dir = ExecutableDir();
    std::filesystem::path cache_dir;
    if (!exe_dir.empty())
    {
        cache_dir = exe_dir / "cache";
    }
    else if (!ov.cfg.data_dir.empty())
    {
        cache_dir = ov.cfg.data_dir / "cache";
    }
    const machine::IUiSkinProvider* provider =
        ov.cfg.game != nullptr ? ov.cfg.game->ui_skin : nullptr;
    (void)ov.skin_atlas.EnsureLoaded(ov.active_backend, ov.cfg.disc, provider, cache_dir);
}

void TickSkinIdleEviction(float dt_sec)
{
    constexpr float kSkinIdleReleaseSec = 30.0F;
    OverlayState& ov = Ov();
    if (!ov.skin_atlas.Loaded())
    {
        ov.skin_idle_sec = 0.0F;
        return;
    }
    const Settings* st = ov.cfg.settings;
    if (st != nullptr && st->ui_style != 0)
    {
        ov.skin_atlas.Release(ov.active_backend);
        ov.skin_idle_sec = 0.0F;
        return;
    }
    const bool hud_needs_skin = st != nullptr && (st->metrics_hud_mode > 0 || st->input_display);
    const bool overlay_busy = ov.mode != OverlayMode::Hidden || !ov.toasts.empty() ||
                              !ov.cfg.initial_surface.empty() || hud_needs_skin;
    if (overlay_busy)
    {
        ov.skin_idle_sec = 0.0F;
        return;
    }
    ov.skin_idle_sec += dt_sec;
    if (ov.skin_idle_sec >= kSkinIdleReleaseSec)
    {
        ov.skin_atlas.Release(ov.active_backend);
        ov.skin_idle_sec = 0.0F;
    }
}

void PlayUiSfx(machine::SkinSfxId id)
{
    OverlayState& ov = Ov();
    if (!ov.skin_atlas.Loaded() || ov.cfg.offscreen)
    {
        return;
    }
    const Settings* st = ov.cfg.settings;
    if (st != nullptr && (st->ui_style != 0 || st->muted || st->mute_output))
    {
        return;
    }
    const float gain = st != nullptr ? std::clamp(st->volume * st->sfx_volume, 0.0F, 1.0F) : 1.0F;
    ov.skin_atlas.PlaySfx(id, gain);
}

theme::UiTheme ActiveTheme()
{
    const OverlayState& ov = Ov();
    if (ov.cfg.settings != nullptr && ov.cfg.settings->ui_style != 0)
    {
        return theme::MakeNeutralTheme();
    }
    return theme::MakeGameTheme(&ov.skin_atlas, true, ov.ui_anim_sec);
}

void BuildMenuModel(OverlayState& ov, ui::Model& model)
{
    static Settings s_fallback;
    Settings& st = ov.cfg.settings != nullptr ? *ov.cfg.settings : s_fallback;
    model.vanilla = ov.cfg.vanilla;
    model.tab_count = st.developer_mode ? static_cast<int>(ui::kMaxMenuTabs)
                                        : static_cast<int>(ui::kDefaultMenuTabs);
    AddGameTab(ov, st, model[static_cast<std::size_t>(OverlayTab::Game)]);
    AddDisplayTab(ov, st, model[static_cast<std::size_t>(OverlayTab::Display)]);
    AddSoundTab(ov, st, model[static_cast<std::size_t>(OverlayTab::Sound)]);
    AddControlsTab(ov, st, model[static_cast<std::size_t>(OverlayTab::Controls)]);
    if (st.developer_mode)
    {
        AddDeveloperTab(ov, st, model[static_cast<std::size_t>(OverlayTab::Developer)]);
    }
    BuildSubView(ov, st, model);
}

void ApplyMenuChanges(OverlayState& ov)
{
#if BOF3_FEATURE_CHEATS
    if (ov.cfg.cheats != nullptr && ov.cfg.settings != nullptr)
    {
        ov.cfg.cheats->SetSettings(ov.cfg.settings->cheats);
    }
#endif
    SaveCurrentSettings();
    if (std::exchange(ov.bindings_dirty, false))
    {
        SaveCurrentKeybindings();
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
    const ui::Vec2 disp = ov.active_backend != nullptr
                              ? ov.active_backend->Input().display_size
                              : ui::Vec2{ui::kDefaultDisplayW, ui::kDefaultDisplayH};
    return ui::MakeFrame(disp, ov.window != nullptr ? SDL_GetWindowDisplayScale(ov.window) : 1.0F,
                         ui::Rect{0.0F, 0.0F, disp.x, disp.y});
}

void ExecuteSoftReset()
{
    OverlayState& ov = Ov();
    if (!ov.cfg.reset_machine)
    {
        return;
    }
    if (machine::Machine* next = ov.cfg.reset_machine(); next != nullptr)
    {
        ov.cfg.machine = next;
        if (ov.cfg.audio != nullptr)
        {
            ov.cfg.audio->ArmSmoothRamp();
        }
#if BOF3_FEATURE_REWIND
        ov.rewind.Clear();
        ov.last_rewind_vsync = 0;
        ov.rewind_has_cancel = false;
#endif
        CloseAllMenus();
        PushToast("Game Soft Reset", ActiveTheme().accent);
    }
    else
    {
        ov.cfg.machine = nullptr;
        PushToast("Soft Reset failed", theme::kDanger);
    }
}

void OpenSoftResetDialog()
{
    OverlayState& ov = Ov();
    OpenMenuOnTab(OverlayTab::Game);
    ov.menu.dialog = true;
    ov.menu.dialog_btn = 0;
    ov.menu.dialog_text = "Restart the game from the beginning? Unsaved progress is lost.";
    ov.menu.dialog_run = [] { DispatchCommand(OverlayCommand::SoftReset); };
}

void OpenConsole()
{
    OverlayState& ov = Ov();
    EnsureSkinAtlasLoaded();
    SetMode(OverlayMode::Console);
    if (ov.active_backend != nullptr)
    {
        ov.active_backend->SetTextInputActive(true);
    }
}

void DrawConsoleMode()
{
    OverlayState& ov = Ov();
    if (ov.mode != OverlayMode::Console || ov.active_backend == nullptr)
    {
        return;
    }
    EnsureSkinAtlasLoaded();
    const ui::TextInputEvent text_ev = ov.active_backend->ConsumeTextInput();
    if (ui::UpdateConsole(ov.console, text_ev, ov.nav_fired, ov))
    {
        CloseAllMenus();
        return;
    }
    const ui::Canvas canvas(ov.active_backend, CurrentFrame());
    ui::DrawConsole(canvas, ov.console, ActiveDevice(), ov.bindings, ActiveTheme());
}

void DrawMainMenuShell()
{
    OverlayState& ov = Ov();
    if (ov.menu_alpha <= kMinVisibleAlpha || ov.active_backend == nullptr)
    {
        return;
    }
    EnsureSkinAtlasLoaded();
    const ui::Canvas canvas(ov.active_backend, CurrentFrame());
    ui::Model model;
    BuildMenuModel(ov, model);
    const theme::UiTheme ui_theme = ActiveTheme();
    if (ov.mode == OverlayMode::MainMenu)
    {
        const ui::InputState in = canvas.Input();
        const ui::Mouse mouse{in.mouse_pos, in.mouse_left_clicked, in.mouse_right_clicked,
                              in.mouse_wheel};
        machine::SkinSfxId sfx = machine::SkinSfxId::Count;
        const ui::Result res =
            ui::Update(canvas, model, ov.menu, ov.nav_fired, mouse, ui_theme, &sfx);
        if (sfx != machine::SkinSfxId::Count)
        {
            PlayUiSfx(sfx);
        }
        if (res == ui::Result::Close)
        {
            CloseAllMenus();
        }
        else if (res == ui::Result::Changed)
        {
            ApplyMenuChanges(ov);
            BuildMenuModel(ov, model);
        }
    }
    ui::Draw(canvas, model, ov.menu, ActiveDevice(), ov.bindings, ov.menu_alpha,
             ov.cfg.game != nullptr ? ov.cfg.game->short_name : std::string_view("Menu"),
             ActiveTheme());
}

} // namespace engine::overlay_detail
