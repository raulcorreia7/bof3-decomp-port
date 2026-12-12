#include "psx/memcard.h"

#include "core/fs.h"
#include "core/log.h"
#include "core/rewind.h"
#include "engine/audio_out.h"
#if BOF3_FEATURE_CHEATS
#include "engine/cheats.h"
#endif
#include "core/math.h"
#include "core/strings.h"
#include "engine/keybindings.h"
#include "engine/options.h"
#include "engine/overlay.h"
#include "engine/saves.h"
#include "engine/settings_table.h"
#include "engine/ui/backend.h"
#include "engine/ui/canvas.h"
#include "engine/ui/console.h"
#include "engine/ui/draw_backend.h"
#include "engine/ui/internal.h"
#include "engine/ui/menu.h"
#include "engine/ui/prompts.h"
#include "engine/ui/theme.h"
#include "engine/ui/views.h"
#include "engine/worker.h"
#include "frontend/video_sdl3.h"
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
#include <functional>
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

void ResetBindings(OverlayState& ov)
{
    ov.bindings = DefaultKeybindings();
    ov.rebind.Cancel();
    SaveCurrentKeybindings(ov);
    PushToast(ov, "Controls reset to defaults", ActiveTheme(ov).accent);
}

void ResetAllSettings(OverlayState& ov)
{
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
        SaveCurrentSettings(ov);
    }
    ResetBindings(ov);
}

void CopySettingValue(const SettingSpec& spec, const Settings& from, Settings& to)
{
    if (spec.get_bool != nullptr && spec.set_bool != nullptr)
    {
        spec.set_bool(to, spec.get_bool(from));
    }
    else if (spec.get_int != nullptr && spec.set_int != nullptr)
    {
        spec.set_int(to, spec.get_int(from));
    }
    else if (spec.get_float != nullptr && spec.set_float != nullptr)
    {
        spec.set_float(to, spec.get_float(from));
    }
    else if (spec.get_string != nullptr && spec.set_string != nullptr)
    {
        spec.set_string(to, spec.get_string(from));
    }
}

void ResetSettingsPage(OverlayState& ov, SettingPage page, std::string_view toast)
{
    if (ov.cfg.settings == nullptr)
    {
        return;
    }
    Settings& st = *ov.cfg.settings;
    const Settings defaults{};
    for (const SettingSpec& spec : SettingsTable())
    {
        if (spec.menu_page == page)
        {
            CopySettingValue(spec, defaults, st);
        }
    }
#if BOF3_FEATURE_CHEATS
    if (ov.cfg.cheats != nullptr)
    {
        ov.cfg.cheats->SetSettings(st.cheats);
    }
#endif
    SaveCurrentSettings(ov);
    PushToast(ov, std::string(toast), ActiveTheme(ov).accent);
}

std::string SlotDetail(const OverlayState& ov, int slot)
{
    const SaveSlotSummary& s = ov.slots[static_cast<std::size_t>(slot - 1)].summary;
    if (s.corrupted)
    {
        return "unreadable";
    }
    return s.occupied ? FormatSlotTimestamp(s.timestamp_sec) : std::string("empty");
}

std::string BadgeForApplyMode(ApplyMode mode)
{
    if (mode == ApplyMode::Restart)
    {
        return "Restart";
    }
    return mode == ApplyMode::OnQuit ? std::string("On quit") : std::string{};
}

std::vector<DynamicChoice> EffectiveDynamicChoices(const SettingSpec& spec, const Settings& st)
{
    std::vector<DynamicChoice> choices = ResolveDynamicChoices(spec);
    if (choices.empty())
    {
        choices.push_back({"", "Default"});
    }
    const std::string cur = spec.get_string != nullptr ? spec.get_string(st) : std::string{};
    if (!cur.empty() &&
        std::ranges::none_of(choices, [&](const DynamicChoice& c) { return c.config_name == cur; }))
    {
        choices.push_back({cur, cur + " (unavailable)"});
    }
    return choices;
}

ui::Row DynamicChoiceRow(const SettingSpec* p, Settings& st)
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
            const auto it = std::ranges::find_if(choices, [&](const DynamicChoice& c)
                                                 { return c.config_name == val; });
            return it == choices.end() ? 0 : static_cast<int>(it - choices.begin());
        },
        [&st, p, choices](int idx)
        {
            if (p->set_string != nullptr && idx >= 0 && std::cmp_less(idx, choices.size()))
            {
                p->set_string(st, choices[static_cast<std::size_t>(idx)].config_name);
            }
        },
        std::string(p->help), BadgeForApplyMode(p->apply_mode));
}

bool HasRealChoice(const SettingSpec& spec, const Settings& st)
{
    if (spec.type == SettingType::Choice)
    {
        return spec.choices.size() > 1U;
    }
    if (spec.type == SettingType::String && spec.has_dynamic_choices)
    {
        return EffectiveDynamicChoices(spec, st).size() > 1U;
    }
    return true;
}

ui::Row BoolRow(const SettingSpec* p, Settings& st, std::string badge)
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
        std::string(p->help), std::move(badge));
}

ui::Row ChoiceRow(const SettingSpec* p, Settings& st, std::string badge)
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
        std::string(p->help), std::move(badge));
}

ui::Row RangeRow(const SettingSpec* p, Settings& st, std::string badge)
{
    if (p->type == SettingType::IntRange)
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
            std::string(p->help), std::move(badge));
    }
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
        std::string(p->help), std::move(badge));
}

ui::Row RowForSetting(const SettingSpec& spec, Settings& st)
{
    const SettingSpec* p = &spec;
    std::string badge = BadgeForApplyMode(spec.apply_mode);
    if (spec.type == SettingType::Bool)
    {
        return BoolRow(p, st, std::move(badge));
    }
    if (spec.type == SettingType::Choice)
    {
        return ChoiceRow(p, st, std::move(badge));
    }
    if (spec.type == SettingType::String && spec.has_dynamic_choices)
    {
        return DynamicChoiceRow(p, st);
    }
    if (spec.type == SettingType::IntRange || spec.type == SettingType::FloatRange)
    {
        return RangeRow(p, st, std::move(badge));
    }
    return ui::Header(std::string(spec.label));
}

void AppendSettingRows(std::vector<ui::Row>& rows, Settings& st, SettingPage page, SettingTier tier,
                       bool vanilla, bool skip_cheats = false)
{
    for (const SettingSpec& spec : SettingsTable())
    {
        if (spec.menu_page == page && spec.menu_tier == tier && !(vanilla && spec.vanilla_off) &&
            !(skip_cheats && spec.section == "cheats") && HasRealChoice(spec, st))
        {
            rows.push_back(RowForSetting(spec, st));
        }
    }
}

void AppendSectionRows(std::vector<ui::Row>& rows, Settings& st, std::string_view section)
{
    for (const SettingSpec& spec : SettingsTable())
    {
        if (spec.section == section && HasRealChoice(spec, st))
        {
            rows.push_back(RowForSetting(spec, st));
        }
    }
}

void OpenSubView(OverlayState& ov, ui::SubViewKind kind) noexcept
{
    ov.menu.sub_view = kind;
    ov.menu.sub_focus = 0;
    ov.menu.sub_scroll = 0.0F;
    ov.menu.in_tabs = false;
}

struct CmdRowSpec
{
    const char* label;
    OverlayCommand cmd;
    const char* confirm;
    const char* help;
};

ui::Row MakeCommandRow(OverlayState& ov, const CmdRowSpec& s)
{
    return ui::Action(
        s.label, [&ov, cmd = s.cmd] { DispatchCommand(ov, cmd); }, {}, s.confirm, s.help);
}

ui::Row MakeSubRow(OverlayState& ov, const char* label, ui::SubViewKind kind,
                   std::function<std::string()> detail, const char* help)
{
    return ui::SubViewRow(label, [&ov, kind] { OpenSubView(ov, kind); }, std::move(detail), help);
}

void AddSessionActions(OverlayState& ov, std::vector<ui::Row>& rows)
{
    static constexpr auto kAdvCmds = std::to_array<CmdRowSpec>({
#if BOF3_FEATURE_SCREENSHOT
        {"Screenshot", OverlayCommand::TakeScreenshot, "",
         "Capture a clean screenshot of the game viewport."},
#endif
        {"Soft Reset", OverlayCommand::SoftReset,
         "Restart the game from the beginning? Unsaved progress is lost.",
         "Restart the emulated console from boot."},
        {"Return to Title", OverlayCommand::ReturnToTitle,
         "Return to the title screen? Unsaved progress is lost.",
         "Reboot the game to its title screen."},
    });
    rows.push_back(ui::Action(
        "Reset All Settings", [&ov] { ResetAllSettings(ov); }, {},
        "Reset every setting and binding to the defaults?",
        "Restore all port settings and bindings to defaults."));
    for (const CmdRowSpec& c : kAdvCmds)
    {
        rows.push_back(MakeCommandRow(ov, c));
    }
}

ui::SubViewKind GameCategoryFor(const SettingSpec& spec)
{
    using Kind = ui::SubViewKind;
    const auto id = spec.id;
    if (spec.section == "cheats")
    {
        return Kind::None;
    }
    if (id == "gameplay.rewind_enabled" || id == "gameplay.suspend_on_quit" ||
        id == "gameplay.crash_backup_minutes" || id == "gameplay.auto_save_area")
    {
        return Kind::RecoverySettings;
    }
    return Kind::GameplaySettings;
}

ui::SubViewKind DisplayCategoryFor(std::string_view id)
{
    using Kind = ui::SubViewKind;
    if (id.starts_with("video.tex") || id == "video.aa_mode")
    {
        return Kind::TextureSettings;
    }
    if (id.starts_with("video.hud") || id == "gameplay.input_display")
    {
        return Kind::DisplayHud;
    }
    if (id == "video.present_shader" || id == "video.post_aa" || id == "video.display_effect")
    {
        return Kind::DisplayFilters;
    }
    return Kind::DisplayColor;
}

ui::SubViewKind CategoryFor(const SettingSpec& spec)
{
    using Kind = ui::SubViewKind;
    const auto id = spec.id;
    switch (spec.menu_page)
    {
    case SettingPage::Game:
        return GameCategoryFor(spec);
    case SettingPage::Display:
        return DisplayCategoryFor(id);
    case SettingPage::Sound:
        return id == "audio.device" || id == "audio.latency" || id == "audio.low_pass"
                   ? Kind::SoundOutput
                   : Kind::SoundBehavior;
    default:
        return Kind::None;
    }
}

void AppendCategoryRows(std::vector<ui::Row>& rows, Settings& st, ui::SubViewKind kind,
                        bool vanilla)
{
    for (const SettingSpec& spec : SettingsTable())
    {
        if (spec.menu_tier == SettingTier::Advanced && CategoryFor(spec) == kind &&
            !(vanilla && spec.vanilla_off) && HasRealChoice(spec, st))
        {
            rows.push_back(RowForSetting(spec, st));
        }
    }
}

void AddCategory(OverlayState& ov, Settings& st, ui::Tab& t, ui::SubViewKind kind,
                 const char* label, const char* help)
{
    // Do not show empty categories when a feature or platform is stripped.
    for (const SettingSpec& spec : SettingsTable())
    {
        if (spec.menu_tier == SettingTier::Advanced && CategoryFor(spec) == kind &&
            !(ov.cfg.vanilla && spec.vanilla_off) && HasRealChoice(spec, st))
        {
            t.rows.push_back(MakeSubRow(ov, label, kind, {}, help));
            return;
        }
    }
}

void AddGameTab(OverlayState& ov, Settings& st, ui::Tab& t)
{
    static constexpr CmdRowSpec kResume{"Resume", OverlayCommand::Resume, "",
                                        "Return immediately to the game."};
    static constexpr CmdRowSpec kExit{"Exit Game", OverlayCommand::ExitGame, "Exit the game?",
                                      "Close the port and return to the desktop."};
    const bool vanilla = ov.cfg.vanilla;
    t.rows.push_back(MakeCommandRow(ov, kResume));
    if (!vanilla)
    {
        t.rows.push_back(MakeSubRow(
            ov, "Save States", ui::SubViewKind::SaveStates, [&ov]
            { return std::format("Slot {}: {}", ov.active_slot, SlotDetail(ov, ov.active_slot)); },
            "Open the 2x5 save-state grid to load, save, or delete slots."));
    }
    AppendSettingRows(t.rows, st, SettingPage::Game, SettingTier::Basic, vanilla, true);
#if BOF3_FEATURE_CHEATS
    if (!vanilla)
    {
        t.rows.push_back(MakeSubRow(
            ov, "Boosters & Cheats", ui::SubViewKind::Boosters,
            [&st]
            {
                const CheatSettings& c = st.cheats;
                const bool on = c.no_random_encounters || c.exp_multiplier > 1 ||
                                c.zenny_multiplier > 1 || c.drop_rate_multiplier > 1;
                return on ? std::string("Active") : std::string("Off");
            },
            "Optional gameplay multipliers, encounter toggle, and party recovery."));
    }
#endif
    if (!vanilla)
    {
        t.rows.push_back(MakeSubRow(
            ov, "Memory Cards", ui::SubViewKind::MemoryCards, [&st]
            { return st.memcard_slot1.empty() ? std::string("card1.mcr") : st.memcard_slot1; },
            "Manage PS1 memory card images."));
#if BOF3_FEATURE_REWIND
        static constexpr CmdRowSpec kRewind{"Rewind Timeline", OverlayCommand::OpenRewind, "",
                                            "Scrub backward through recent gameplay frames."};
        t.rows.push_back(MakeCommandRow(ov, kRewind));
#endif
    }
    AddCategory(ov, st, t, ui::SubViewKind::GameplaySettings, "Gameplay",
                "Dialogue, battle, fast-forward and loading options.");
    AddCategory(ov, st, t, ui::SubViewKind::RecoverySettings, "Saving & Recovery",
                "Automatic saves, suspend and rewind history.");
    t.rows.push_back(MakeSubRow(ov, "Session & Reset", ui::SubViewKind::SessionActions, {},
                                "Screenshots, restart and reset settings."));
    t.rows.push_back(MakeCommandRow(ov, kExit));
}

void AddDisplayTab(OverlayState& ov, Settings& st, ui::Tab& t)
{
    AppendSettingRows(t.rows, st, SettingPage::Display, SettingTier::Basic, ov.cfg.vanilla);
    AddCategory(ov, st, t, ui::SubViewKind::DisplayFilters, "Screen Filters",
                "Output scaling, anti-aliasing and display effects.");
    AddCategory(ov, st, t, ui::SubViewKind::TextureSettings, "Textures & Rendering",
                "Texture sampling, scaling and internal anti-aliasing.");
    AddCategory(ov, st, t, ui::SubViewKind::DisplayColor, "Color & Timing",
                "Dithering, color depth, flash reduction and VSync.");
    AddCategory(ov, st, t, ui::SubViewKind::DisplayHud, "HUD & Overlays",
                "HUD position, opacity and input display.");
    t.rows.push_back(ui::Action(
        "Reset Display Settings", [&ov]
        { ResetSettingsPage(ov, SettingPage::Display, "Display settings reset to defaults"); }, {},
        "Reset every Display setting to its default?"));
}

void AddSoundTab(OverlayState& ov, Settings& st, ui::Tab& t)
{
    AppendSettingRows(t.rows, st, SettingPage::Sound, SettingTier::Basic, ov.cfg.vanilla);
    AddCategory(ov, st, t, ui::SubViewKind::SoundOutput, "Output & Latency",
                "Output device, audio latency and low-pass filter.");
    AddCategory(ov, st, t, ui::SubViewKind::SoundBehavior, "Audio Behavior",
                "Audio and pause behavior during fast-forward or focus loss.");
    t.rows.push_back(ui::Action(
        "Reset Sound Settings",
        [&ov] { ResetSettingsPage(ov, SettingPage::Sound, "Sound settings reset to defaults"); },
        {}, "Reset every Sound setting to its default?"));
}

void AddStickSliders(OverlayState& ov, std::vector<ui::Row>& rows)
{
    struct StickSliderSpec
    {
        const char* label;
        float StickConfig::* field;
        int lo;
        const char* help;
    };

    static constexpr std::array<StickSliderSpec, 4> kStickSliders = {{
        {"Left Stick Dead Zone", &StickConfig::left_deadzone, 0,
         "Inner dead zone for movement stick input."},
        {"Diagonal Threshold", &StickConfig::left_diagonal, 0,
         "Off-axis threshold for 8-way diagonal detection."},
        {"Camera Stick Dead Zone", &StickConfig::right_deadzone, 0,
         "Inner dead zone for right-stick L1/R1 camera turn."},
        {"Trigger Threshold", &StickConfig::trigger_threshold, kTriggerMinPercent,
         "Press depth required to trigger L2/R2."},
    }};
    for (const StickSliderSpec& s : kStickSliders)
    {
        float& val = ov.bindings.sticks.*(s.field);
        rows.push_back(ui::Slider(
            s.label, s.lo, kStickMaxPercent, kPercentStep, "%",
            [&val] { return static_cast<int>(std::lround(val * kPercentF)); },
            [&val, &ov](int p)
            {
                val = static_cast<float>(p) / kPercentF;
                ov.bindings_dirty = true;
            },
            s.help));
    }
}

void AddControlsTab(OverlayState& ov, Settings& st, ui::Tab& t)
{
    const auto customize = [] { return std::string("Customize"); };
    AppendSettingRows(t.rows, st, SettingPage::Controls, SettingTier::Basic, ov.cfg.vanilla);
    t.rows.push_back(MakeSubRow(ov, "Gamepad Bindings", ui::SubViewKind::GamepadBindings, customize,
                                "Remap gamepad buttons and chords."));
    t.rows.push_back(MakeSubRow(ov, "Keyboard Bindings", ui::SubViewKind::KeyboardBindings,
                                customize, "Remap keyboard keys and shortcuts."));
    t.rows.push_back(ui::Action(
        "Reset Controls", [&ov] { ResetBindings(ov); }, {},
        "Reset all key and button bindings to their defaults?",
        "Restore default gamepad and keyboard bindings."));
    t.rows.push_back(MakeSubRow(ov, "Stick & Trigger Tuning", ui::SubViewKind::StickSettings, {},
                                "Tune dead zones, diagonals and trigger thresholds."));
    if (!ov.cfg.vanilla)
    {
        t.rows.push_back(
            MakeSubRow(ov, "Radial Menu Slots", ui::SubViewKind::RadialSlots, customize,
                       "Assign quick commands and cheats to the 6 radial menu wedges."));
    }
}

void AddDeveloperTab(OverlayState& ov, Settings& st, ui::Tab& t)
{
    static constexpr std::array<const char*, 4> kLogNames = {"error", "warn", "info", "debug"};
    static constexpr CmdRowSpec kConsole{"Open Console (~)", OverlayCommand::OpenConsole, "",
                                         "Open the live log and command console."};
    t.rows.push_back(MakeCommandRow(ov, kConsole));
    t.rows.push_back(ui::Choice(
        "Log Level", {"Error", "Warn", "Info", "Debug"},
        [] { return static_cast<int>(core::Log::GetLevel()); },
        [&st](int idx)
        {
            const auto lvl = static_cast<core::LogLevel>(core::Clamp(idx, 0, 3));
            core::Log::SetLevel(lvl);
            st.log_level = kLogNames[static_cast<std::size_t>(lvl)];
        },
        "Set runtime log verbosity immediately."));
    AppendSettingRows(t.rows, st, SettingPage::Developer, SettingTier::Basic, false);
    t.rows.push_back(ui::Action(
        "Open Config Folder",
        [&ov]
        {
            const std::filesystem::path dir = !ov.cfg.settings_file.empty()
                                                  ? ov.cfg.settings_file.parent_path()
                                                  : ov.cfg.save_dir;
            if (!dir.empty() && !SDL_OpenURL(("file://" + dir.string()).c_str()))
            {
                PushToast(ov, "Could not open config folder", theme::kDanger);
            }
        },
        {}, {}, "Open the folder containing bof3.toml and saves."));
    t.rows.push_back(ui::Action(
        "Run Diagnostics",
        [&ov]
        {
            OpenConsole(ov);
            ui::ExecuteConsoleCommand(ov.console, "status", ov);
        },
        {}, {}, "Open console and print current runtime diagnostic status."));
}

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
        used += psx::IsMemCardSlotOccupied(*bytes, slot) ? 1 : 0;
    }
    return used;
}

void AddUniqueName(std::vector<std::string>& names, std::string n)
{
    if (!n.empty() && std::ranges::find(names, n) == names.end())
    {
        names.push_back(std::move(n));
    }
}

std::vector<std::string> CollectCardNames(const std::filesystem::path& dir, const Settings& st)
{
    std::vector<std::string> names;
    AddUniqueName(names, st.memcard_slot1.empty() ? "card1.mcr" : st.memcard_slot1);
    AddUniqueName(names, st.memcard_slot2.empty() ? "card2.mcr" : st.memcard_slot2);
    std::error_code ec;
    if (!dir.empty() && std::filesystem::is_directory(dir, ec))
    {
        for (const auto& entry : std::filesystem::directory_iterator(dir, ec))
        {
            if (entry.is_regular_file(ec) && entry.path().extension() == ".mcr")
            {
                AddUniqueName(names, entry.path().filename().generic_string());
            }
        }
    }
    std::ranges::sort(names);
    return names;
}

std::vector<MemCardEntry> ListMemoryCardImages(const std::filesystem::path& dir, const Settings& st)
{
    std::vector<std::string> names = CollectCardNames(dir, st);
    std::vector<MemCardEntry> out;
    out.reserve(names.size());
    std::error_code ec;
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
        const std::string cand = std::format("{}{}.mcr", stem, i);
        if (cand != slot1 && cand != slot2 &&
            (dir.empty() || !std::filesystem::exists(dir / cand, ec)))
        {
            return cand;
        }
    }
    return std::format("{}_new.mcr", stem);
}

void WriteCardImage(OverlayState& ov, const std::filesystem::path& dir, const std::string& name,
                    std::span<const std::uint8_t> data, const std::string& ok_msg,
                    const std::string& fail_msg)
{
    const bool ok = core::WriteFileAtomic(dir / name, data);
    PushToast(ov, ok ? ok_msg : fail_msg, ok ? ActiveTheme(ov).accent : theme::kDanger);
}

void CreateOrCopyCard(OverlayState& ov, const std::filesystem::path& dir, const Settings& st,
                      const std::string& src_name)
{
    if (dir.empty())
    {
        PushToast(ov, "Memory card directory unavailable", theme::kDanger);
        return;
    }
    SharedDiskWorker().Flush();
    std::vector<std::uint8_t> data;
    std::string dst_name;
    if (src_name.empty())
    {
        dst_name = NextFreeCardName(dir, "card", st.memcard_slot1, st.memcard_slot2);
        psx::FormatBlankMemCard(data);
        WriteCardImage(ov, dir, dst_name, data, std::format("Created {}", dst_name),
                       std::format("Failed to create {}", dst_name));
        return;
    }
    dst_name =
        NextFreeCardName(dir, std::filesystem::path(src_name).stem().generic_string() + "_copy");
    if (const auto bytes = core::ReadFileBytes(dir / src_name))
    {
        if (!psx::IsMemCardImage(*bytes))
        {
            PushToast(ov, std::format("Invalid memory card image {}", src_name), theme::kDanger);
            return;
        }
        data = *bytes;
    }
    else
    {
        psx::FormatBlankMemCard(data);
    }
    WriteCardImage(ov, dir, dst_name, data, std::format("Copied {} -> {}", src_name, dst_name),
                   std::format("Failed to copy {}", src_name));
}

void DeleteCardImage(OverlayState& ov, const std::filesystem::path& dir, Settings& st,
                     const std::string& name)
{
    SharedDiskWorker().Flush();
    std::error_code ec;
    if (dir.empty() || !std::filesystem::remove(dir / name, ec))
    {
        if (!dir.empty())
        {
            PushToast(ov, std::format("Could not delete {}", name), theme::kDanger);
        }
        return;
    }
    st.memcard_slot1 = st.memcard_slot1 == name ? "card1.mcr" : st.memcard_slot1;
    st.memcard_slot2 = st.memcard_slot2 == name ? "card2.mcr" : st.memcard_slot2;
    SaveCurrentSettings(ov);
    PushToast(ov, std::format("Deleted {}", name), ActiveTheme(ov).accent);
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
            const auto it = std::ranges::find(names, slot_field);
            return it == names.end() ? 0 : static_cast<int>(it - names.begin());
        },
        [&slot_field, names](int idx)
        {
            if (idx >= 0 && std::cmp_less(idx, names.size()))
            {
                slot_field = names[static_cast<std::size_t>(idx)];
            }
        },
        std::move(help));
}

void BuildMemoryCardsSubView(OverlayState& ov, Settings& st, ui::Model& m)
{
    m.sub_title = "Memory Cards";
    const std::filesystem::path dir =
        !ov.cfg.save_dir.empty() ? ov.cfg.save_dir : OverlayDataDir(ov);
    const std::vector<MemCardEntry> cards = ListMemoryCardImages(dir, st);
    m.sub_rows.push_back(CardSlotPickerRow("Slot 1 Card", st.memcard_slot1, cards,
                                           "Active PS1 memory card image in Slot 1."));
    m.sub_rows.push_back(CardSlotPickerRow("Slot 2 Card", st.memcard_slot2, cards,
                                           "Active PS1 memory card image in Slot 2."));
    m.sub_rows.push_back(ui::Action(
        "Create New Card", [&ov, dir, &st] { CreateOrCopyCard(ov, dir, st, {}); }, {}, {},
        "Create a new formatted 128 KB PS1 memory card image."));
    const std::array<std::pair<const char*, std::string>, 2> copy_slots = {{
        {"Copy Slot 1 Card", st.memcard_slot1.empty() ? "card1.mcr" : st.memcard_slot1},
        {"Copy Slot 2 Card", st.memcard_slot2.empty() ? "card2.mcr" : st.memcard_slot2},
    }};
    for (const auto& [label, slot] : copy_slots)
    {
        m.sub_rows.push_back(ui::Action(
            label, [&ov, dir, &st, slot] { CreateOrCopyCard(ov, dir, st, slot); },
            [slot] { return slot; }, std::format("Create a backup copy of {}?", slot),
            "Duplicate this memory card image."));
    }
    m.sub_rows.push_back(ui::Header("Card Images"));
    for (const MemCardEntry& card : cards)
    {
        if (!card.exists)
        {
            continue;
        }
        m.sub_rows.push_back(ui::Action(
            std::format("Delete {}", card.name),
            [&ov, dir, &st, name = card.name] { DeleteCardImage(ov, dir, st, name); },
            [blocks = card.used_blocks] { return std::format("{}/15 blocks", blocks); },
            std::format("Delete memory card '{}'? All saves on it will be lost.", card.name),
            "Remove this memory card file from disk."));
    }
}

void BuildSaveStatesSubView(OverlayState& ov, ui::Model& m)
{
    for (std::size_t i = 0U; i < ui::kSaveGridSlots; ++i)
    {
        const SaveSlotCard& card = ov.slots[i];
        m.save_grid[i] = {static_cast<int>(i) + 1, card.summary.occupied, card.summary.corrupted,
                          SlotDetail(ov, static_cast<int>(i) + 1), card.texture};
    }
    m.save_grid_run = [&ov](int slot, int action)
    {
        static constexpr std::array<void (*)(OverlayState&, int), 3> kOps = {DoLoadSlot, DoSaveSlot,
                                                                             DoDeleteSlot};
        ov.active_slot = slot;
        kOps[static_cast<std::size_t>(core::Clamp(action, 0, 2))](ov, slot);
    };
}

std::string HumanizeActionName(std::string_view name)
{
    std::string label(name);
    std::ranges::replace(label, '_', ' ');
    if (!label.empty())
    {
        label[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(label[0])));
    }
    return label;
}

std::string FormatBindings(const OverlayState& ov, InputAction action, bool pad)
{
    if (ov.rebind.active && ov.rebind.action == action)
    {
        return "Press a button...";
    }
    const auto i = static_cast<std::size_t>(action);
    const std::vector<std::string>& list = pad ? ov.bindings.pad[i] : ov.bindings.keys[i];
    std::string out;
    for (const std::string& s : list)
    {
        if (!out.empty())
        {
            out += ", ";
        }
        out += s;
    }
    return out.empty() ? std::string("Unbound") : out;
}

void BuildBindingsSubView(OverlayState& ov, bool pad, ui::Model& m)
{
    m.sub_title = pad ? "Gamepad Bindings" : "Keyboard Bindings";
    for (const ActionSpec& spec : ActionRegistry())
    {
        m.sub_rows.push_back(ui::Action(
            HumanizeActionName(spec.name), [&ov, spec, pad] { ov.rebind.Begin(spec.action, pad); },
            [&ov, action = spec.action, pad] { return FormatBindings(ov, action, pad); }, {},
            "Press Confirm, then press the desired button or chord."));
    }
}

void BuildSearchSubView(OverlayState& ov, Settings& st, ui::Model& m)
{
    m.sub_title = ov.menu.search_typing ? "Type a search; Enter to browse" : "Search Settings";
    m.sub_rows.push_back(ui::Action(
        "Edit Search", [&ov] { ov.menu.search_typing = true; },
        [&ov] { return ov.menu.search_query.empty() ? std::string("All") : ov.menu.search_query; },
        {}, "Find settings by name, description or configuration key."));
    m.sub_rows.push_back(ui::Action("Clear Search",
                                    [&ov]
                                    {
                                        ov.menu.search_query.clear();
                                        ov.menu.sub_focus = 0;
                                        ov.menu.sub_scroll = 0.0F;
                                    }));
    const auto query = core::LowerAscii(core::TrimAscii(ov.menu.search_query));
    const auto words = core::SplitTrimmed(query, ' ');
    for (const SettingSpec& spec : SettingsTable())
    {
        if (spec.menu_page == SettingPage::None ||
            (spec.menu_page == SettingPage::Developer && !st.developer_mode) ||
            (ov.cfg.vanilla && spec.vanilla_off) || !HasRealChoice(spec, st))
        {
            continue;
        }
        const auto text = core::LowerAscii(std::string(spec.label) + " " + std::string(spec.help) +
                                           " " + std::string(spec.id));
        if (std::ranges::all_of(words, [&text](std::string_view word)
                                { return text.find(word) != std::string::npos; }))
        {
            m.sub_rows.push_back(RowForSetting(spec, st));
        }
    }
    if (m.sub_rows.size() == 2U)
    {
        m.sub_rows.push_back(ui::Header("No matching settings"));
    }
}

void UpdateSearchText(OverlayState& ov)
{
    const ui::TextInputEvent input = ov.active_backend->ConsumeTextInput();
    constexpr std::size_t kMaxSearchBytes = 80U;
    for (const char ch : input.text)
    {
        // Setting labels and keys are ASCII; do not split UTF-8 input.
        if (ch >= ' ' && ch <= '~' && ov.menu.search_query.size() < kMaxSearchBytes)
        {
            ov.menu.search_query.push_back(ch);
        }
    }
    if (input.backspace && !ov.menu.search_query.empty())
    {
        ov.menu.search_query.pop_back();
    }
    if (input.enter || input.escape ||
        (ov.last_input_gamepad &&
         (ov.nav_fired & (ui::Bit(ui::NavKey::Confirm) | ui::Bit(ui::NavKey::Back))) != 0U))
    {
        ov.menu.search_typing = false;
    }
    ov.menu.sub_focus = 0;
    ov.menu.sub_scroll = 0.0F;
}

#if BOF3_FEATURE_CHEATS
void BuildBoostersSubView(OverlayState& ov, Settings& st, ui::Model& m)
{
    static constexpr std::array<CmdRowSpec, 2> kBoosterCmds = {{
        {"Restore Party HP / AP", OverlayCommand::RestoreParty, "",
         "Refill active party members' HP and AP immediately."},
        {"Grant Max Zenny", OverlayCommand::GrantMaxZenny, "",
         "Set party Zenny to the maximum value."},
    }};
    m.sub_title = "Boosters & Cheats";
    AppendSectionRows(m.sub_rows, st, "cheats");
    for (const CmdRowSpec& c : kBoosterCmds)
    {
        m.sub_rows.push_back(MakeCommandRow(ov, c));
    }
}
#endif

void BuildCategorySubView(OverlayState& ov, Settings& st, ui::Model& m)
{
    using Kind = ui::SubViewKind;

    struct CategoryTitle
    {
        Kind kind;
        const char* title;
    };

    static constexpr std::array<CategoryTitle, 8> kTitles = {{
        {Kind::GameplaySettings, "Gameplay"},
        {Kind::RecoverySettings, "Saving & Recovery"},
        {Kind::DisplayFilters, "Screen Filters"},
        {Kind::TextureSettings, "Textures & Rendering"},
        {Kind::DisplayColor, "Color & Timing"},
        {Kind::DisplayHud, "HUD & Overlays"},
        {Kind::SoundOutput, "Output & Latency"},
        {Kind::SoundBehavior, "Audio Behavior"},
    }};
    for (const auto& entry : kTitles)
    {
        if (entry.kind == ov.menu.sub_view)
        {
            m.sub_title = entry.title;
            AppendCategoryRows(m.sub_rows, st, entry.kind, ov.cfg.vanilla);
            return;
        }
    }
}

void BuildSubView(OverlayState& ov, Settings& st, ui::Model& m)
{
    m.sub_title.clear();
    m.sub_rows.clear();
    switch (ov.menu.sub_view)
    {
    case ui::SubViewKind::SaveStates:
        BuildSaveStatesSubView(ov, m);
        break;
    case ui::SubViewKind::Boosters:
#if BOF3_FEATURE_CHEATS
        BuildBoostersSubView(ov, st, m);
#endif
        break;
    case ui::SubViewKind::GamepadBindings:
    case ui::SubViewKind::KeyboardBindings:
        BuildBindingsSubView(ov, ov.menu.sub_view == ui::SubViewKind::GamepadBindings, m);
        break;
    case ui::SubViewKind::MemoryCards:
        BuildMemoryCardsSubView(ov, st, m);
        break;
    case ui::SubViewKind::RadialSlots:
        m.sub_title = "Radial Menu Slots";
        AppendSectionRows(m.sub_rows, st, "radial");
        break;
    case ui::SubViewKind::SearchSettings:
        BuildSearchSubView(ov, st, m);
        break;
    case ui::SubViewKind::SessionActions:
        m.sub_title = "Session & Reset";
        AddSessionActions(ov, m.sub_rows);
        break;
    case ui::SubViewKind::StickSettings:
        m.sub_title = "Stick & Trigger Tuning";
        AddStickSliders(ov, m.sub_rows);
        break;
    default:
        BuildCategorySubView(ov, st, m);
        break;
    }
}

}

ui::Row MakeSettingRow(const SettingSpec& spec, Settings& settings)
{
    return RowForSetting(spec, settings);
}

void EnsureSkinAtlasLoaded(OverlayState& ov)
{
    ov.skin_idle_sec = 0.0F;
    if (ov.skin_atlas.Loaded() || ov.skin_atlas.Attempted())
    {
        return;
    }
    const std::filesystem::path base = !ExecutableDir().empty() ? ExecutableDir() : ov.cfg.data_dir;
    const machine::IUiSkinProvider* provider =
        ov.cfg.game != nullptr ? ov.cfg.game->ui_skin : nullptr;
    (void)ov.skin_atlas.EnsureLoaded(ov.active_backend, ov.cfg.disc, provider,
                                     base.empty() ? std::filesystem::path{} : (base / "cache"));
}

void TickSkinIdleEviction(OverlayState& ov, float dt_sec)
{
    constexpr float kSkinIdleReleaseSec = 30.0F;
    if (!ov.skin_atlas.Loaded())
    {
        ov.skin_idle_sec = 0.0F;
        return;
    }
    const Settings* st = ov.cfg.settings;
    const bool busy = ov.mode != OverlayMode::Hidden || !ov.toasts.empty() ||
                      !ov.cfg.initial_surface.empty() ||
                      (st != nullptr && (st->metrics_hud_mode > 0 || st->input_display));
    if (busy)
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

void PlayUiSfx(OverlayState& ov, machine::SkinSfxId id)
{
    const Settings* st = ov.cfg.settings;
    if (!ov.skin_atlas.Loaded() || ov.cfg.offscreen ||
        (st != nullptr && (st->muted || st->mute_output)))
    {
        return;
    }
    ov.skin_atlas.PlaySfx(ov.cfg.audio, id,
                          st != nullptr ? core::Clamp(st->volume * st->sfx_volume, 0.0F, 1.0F)
                                        : 1.0F);
}

theme::UiTheme ActiveTheme(const OverlayState& ov)
{
    return theme::MakeGameTheme(&ov.skin_atlas, true, ov.ui_anim_sec);
}

void BuildMenuModel(OverlayState& ov, ui::Model& model)
{
    struct TabDef
    {
        const char* name;
        const char* help;
        void (*build)(OverlayState&, Settings&, ui::Tab&);
    };

    static constexpr std::array<TabDef, ui::kMaxMenuTabs> kTabs = {{
        {"Game", "Resume play, save states, boosters, and session actions.", AddGameTab},
        {"Display", "Resolution, aspect ratio, presentation look, and HUD.", AddDisplayTab},
        {"Sound", "Volume sliders, mute toggle, latency, and focus audio behavior.", AddSoundTab},
        {"Controls", "Button prompt style, pad/keyboard bindings, and stick tuning.",
         AddControlsTab},
        {"Developer", "Debug console, log verbosity, VRAM inspection, and diagnostics.",
         AddDeveloperTab},
    }};
    static Settings s_fallback;
    Settings& st = ov.cfg.settings != nullptr ? *ov.cfg.settings : s_fallback;
    model.vanilla = ov.cfg.vanilla;
    model.tab_count = st.developer_mode ? static_cast<int>(ui::kMaxMenuTabs)
                                        : static_cast<int>(ui::kDefaultMenuTabs);
    for (int i = 0; i < model.tab_count; ++i)
    {
        const auto idx = static_cast<std::size_t>(i);
        model[idx].name = kTabs[idx].name;
        model[idx].help = kTabs[idx].help;
        model[idx].rows.clear();
        kTabs[idx].build(ov, st, model[idx]);
        model[idx].rows.push_back(MakeSubRow(ov, "Search Settings", ui::SubViewKind::SearchSettings,
                                             {}, "Find a setting across all categories."));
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
    SaveCurrentSettings(ov);
    if (std::exchange(ov.bindings_dirty, false))
    {
        SaveCurrentKeybindings(ov);
    }
}

ui::Device ActiveDevice(const OverlayState& ov)
{
    if (!ov.last_input_gamepad)
    {
        return ui::Device::Keyboard;
    }
    constexpr std::array<ui::Device, 3> kForced = {ui::Device::PlayStation, ui::Device::Xbox,
                                                   ui::Device::Switch};
    const int style = ov.cfg.settings != nullptr ? ov.cfg.settings->glyph_style : 0;
    return style >= 1 && std::cmp_less_equal(style, kForced.size())
               ? kForced[static_cast<std::size_t>(style - 1)]
               : ov.pad_device;
}

ui::Rect GameViewportRect(const ui::Vec2& disp, float dpi, SDL_Window* window)
{
    ui::Rect game_rect{0.0F, 0.0F, disp.x, disp.y};
    const frontend::DisplayViewport vp = frontend::GetDisplayViewport();
    if (vp.w <= 0 || vp.h <= 0)
    {
        return game_rect;
    }
    float sx = dpi > 0.0F ? dpi : 1.0F;
    float sy = sx;
    if (window != nullptr && disp.x > 0.0F && disp.y > 0.0F)
    {
        int px_w = 0;
        int px_h = 0;
        SDL_GetWindowSizeInPixels(window, &px_w, &px_h);
        if (px_w > 0 && px_h > 0)
        {
            sx = static_cast<float>(px_w) / disp.x;
            sy = static_cast<float>(px_h) / disp.y;
        }
    }
    const float x0 = static_cast<float>(vp.x) / sx;
    const float y0 = static_cast<float>(vp.y) / sy;
    return ui::Rect{x0, y0, x0 + (static_cast<float>(vp.w) / sx),
                    y0 + (static_cast<float>(vp.h) / sy)};
}

ui::UiFrame CurrentFrame(const OverlayState& ov)
{
    const ui::Vec2 disp = ov.active_backend != nullptr
                              ? ov.active_backend->Input().display_size
                              : ui::Vec2{ui::kDefaultDisplayW, ui::kDefaultDisplayH};
    const float dpi = ov.window != nullptr ? SDL_GetWindowDisplayScale(ov.window) : 1.0F;
    return ui::MakeFrame(disp, dpi, GameViewportRect(disp, dpi, ov.window));
}

void ExecuteSoftReset(OverlayState& ov)
{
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
        if (core::RewindBuffer* rewind = ActiveRewind(ov); rewind != nullptr)
        {
            rewind->Clear();
        }
        ov.last_rewind_vsync = 0;
        ov.rewind_has_cancel = false;
        std::vector<std::uint8_t>().swap(ov.rewind_cancel_snap);
#endif
        CloseAllMenus(ov);
        PushToast(ov, "Game Soft Reset", ActiveTheme(ov).accent);
        return;
    }
    ov.cfg.machine = nullptr;
    PushToast(ov, "Soft Reset failed", theme::kDanger);
}

void ExecuteReturnToTitle(OverlayState& ov)
{
    const auto reset = ov.cfg.reset_to_title ? ov.cfg.reset_to_title : ov.cfg.reset_machine;
    if (!reset)
    {
        return;
    }
    if (machine::Machine* next = reset(); next != nullptr)
    {
        next->SetSkipLogo(true);
        ov.cfg.machine = next;
        if (ov.cfg.audio != nullptr)
        {
            ov.cfg.audio->ArmSmoothRamp();
        }
#if BOF3_FEATURE_REWIND
        if (core::RewindBuffer* rewind = ActiveRewind(ov); rewind != nullptr)
        {
            rewind->Clear();
        }
        ov.last_rewind_vsync = 0;
        ov.rewind_has_cancel = false;
        std::vector<std::uint8_t>().swap(ov.rewind_cancel_snap);
#endif
        CloseAllMenus(ov);
        PushToast(ov, "Returning to title", ActiveTheme(ov).accent);
        return;
    }
    ov.cfg.machine = nullptr;
    PushToast(ov, "Return to title failed", theme::kDanger);
}

void OpenSoftResetDialog(OverlayState& ov)
{
    OpenMenuOnTab(ov, OverlayTab::Game);
    ov.menu.dialog = true;
    ov.menu.dialog_btn = 0;
    ov.menu.dialog_text = "Restart the game from the beginning? Unsaved progress is lost.";
    ov.menu.dialog_run = [&ov] { DispatchCommand(ov, OverlayCommand::SoftReset); };
}

void OpenConsole(OverlayState& ov)
{
    EnsureSkinAtlasLoaded(ov);
    SetMode(ov, OverlayMode::Console);
    if (ov.active_backend != nullptr)
    {
        ov.active_backend->SetTextInputActive(true);
    }
}

void DrawConsoleMode(OverlayState& ov)
{
    if (ov.mode != OverlayMode::Console || ov.active_backend == nullptr)
    {
        return;
    }
    EnsureSkinAtlasLoaded(ov);
    if (ui::UpdateConsole(ov.console, ov.active_backend->ConsumeTextInput(), ov.nav_fired, ov))
    {
        CloseAllMenus(ov);
        return;
    }
    ui::DrawConsole(ui::Canvas(ov.active_backend, CurrentFrame(ov)), ov.console, ActiveDevice(ov),
                    ov.bindings, ActiveTheme(ov));
}

static void UpdateMenuFromInput(OverlayState& ov, const ui::Canvas& canvas, ui::Model& model,
                                const theme::UiTheme& ui_theme)
{
    const ui::InputState in = canvas.Input();
    const ui::Mouse mouse{in.mouse_pos, in.mouse_left_clicked, in.mouse_right_clicked,
                          in.mouse_wheel};
    machine::SkinSfxId sfx = machine::SkinSfxId::Count;
    const ui::Result res = ui::Update(canvas, model, ov.menu, ov.nav_fired, mouse, ui_theme, &sfx);
    if (sfx != machine::SkinSfxId::Count)
    {
        PlayUiSfx(ov, sfx);
    }
    if (res == ui::Result::Close)
    {
        CloseAllMenus(ov);
    }
    else if (res == ui::Result::Changed)
    {
        ApplyMenuChanges(ov);
        BuildMenuModel(ov, model);
    }
}

void DrawMainMenuShell(OverlayState& ov)
{
    if (ov.menu_alpha <= kMinVisibleAlpha || ov.active_backend == nullptr)
    {
        return;
    }
    EnsureSkinAtlasLoaded(ov);
    const ui::Canvas canvas(ov.active_backend, CurrentFrame(ov));
    const bool typing = ov.mode == OverlayMode::MainMenu &&
                        ov.menu.sub_view == ui::SubViewKind::SearchSettings &&
                        ov.menu.search_typing;
    if (typing)
    {
        UpdateSearchText(ov);
    }
    ui::Model model;
    BuildMenuModel(ov, model);
    const theme::UiTheme ui_theme = ActiveTheme(ov);
    if (ov.mode == OverlayMode::MainMenu && !typing)
    {
        UpdateMenuFromInput(ov, canvas, model, ui_theme);
    }
    if (ov.mode == OverlayMode::MainMenu)
    {
        ov.active_backend->SetTextInputActive(ov.menu.sub_view == ui::SubViewKind::SearchSettings &&
                                              ov.menu.search_typing);
    }
    ui::Draw(canvas, model, ov.menu, ActiveDevice(ov), ov.bindings, ov.menu_alpha,
             ov.cfg.game != nullptr ? ov.cfg.game->short_name : std::string_view("Menu"),
             ActiveTheme(ov));
}

}
