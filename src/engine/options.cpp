#include "engine/options.h"

#include "core/fs.h"
#include "core/log.h"
#include "core/strings.h"
#include "engine/keybindings.h"
#include "engine/settings_table.h"
#include "machine/game.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#define TOML_EXCEPTIONS 0
#include <toml++/toml.hpp>

namespace engine
{
namespace
{
constexpr std::string_view kUntilImage = "image:";
constexpr int kDecimalBase = 10;

std::vector<VBlankAnchor> ParseAnchors(std::string_view list)
{
    std::vector<VBlankAnchor> anchors;
    while (!list.empty())
    {
        const auto comma = list.find(',');
        VBlankAnchor anchor;
        if (!ParseVBlankAnchor(list.substr(0, comma), anchor))
        {
            break;
        }
        anchors.push_back(std::move(anchor));
        list.remove_prefix(comma == std::string_view::npos ? list.size() : comma + 1);
    }
    return anchors;
}

template <bool Options::* Field>
void SetFlag(Options& options, [[maybe_unused]] std::span<const char* const> args)
{
    options.*Field = true;
}

template <std::filesystem::path Options::* Field>
void SetPath(Options& options, std::span<const char* const> args)
{
    options.*Field = args[0];
}

struct OptionSpec
{
    std::string_view name;
    int arity = 0;
    void (*apply)(Options& options, std::span<const char* const> args) = nullptr;
};

constexpr std::array<OptionSpec, 51> kOptionSpecs = {{
    {"--help", 0, SetFlag<&Options::help>},
    {"-h", 0, SetFlag<&Options::help>},
    {"--help-all", 0, SetFlag<&Options::help_all>},
    {"--doctor", 0, SetFlag<&Options::doctor>},
    {"--headless", 0, SetFlag<&Options::headless>},
    {"--offscreen", 0, SetFlag<&Options::offscreen>},
    {"--mute-audio", 0, SetFlag<&Options::mute_audio>},
    {"--no-audio-output", 0, SetFlag<&Options::mute_audio>},
    {"--unthrottled", 0, SetFlag<&Options::unthrottled>},
    {"--fast-cd-load", 0, SetFlag<&Options::fast_cd_load>},
    {"--vanilla", 0, SetFlag<&Options::vanilla>},
    {"--dev", 0, SetFlag<&Options::dev_mode>},
    {"--hud-mode", 1, [](Options& o, std::span<const char* const> a)
     { o.hud_mode = static_cast<int>(std::strtol(a[0], nullptr, kDecimalBase)); }},
    {"--ui-backend", 1, [](Options& o, std::span<const char* const> a)
     { o.ui_backend = core::LowerAscii(a[0]) == "imgui" ? 0 : 1; }},
    {"--ui-theme", 1, [](Options& o, std::span<const char* const> a)
     { o.ui_theme = core::LowerAscii(a[0]) == "neutral" ? 1 : 0; }},
    {"--ui-open", 1, [](Options& o, std::span<const char* const> a) { o.ui_open = a[0]; }},
    {"--vram-dump", 0, SetFlag<&Options::vram_dump>},
    {"--load-only", 0, SetFlag<&Options::load_only>},
    {"--list-missing", 0, SetFlag<&Options::list_missing>},
    {"--verbose", 0, [](Options& o, std::span<const char* const>) { ++o.verbosity; }},
    {"-v", 0, [](Options& o, std::span<const char* const>) { ++o.verbosity; }},
    {"--quiet", 0, [](Options& o, std::span<const char* const>) { --o.verbosity; }},
    {"-q", 0, [](Options& o, std::span<const char* const>) { --o.verbosity; }},
    {"--disc", 1, SetPath<&Options::disc>},
    {"--config", 1, SetPath<&Options::config>},
    {"--log-file", 1, SetPath<&Options::log_file>},
    {"--input", 1, SetPath<&Options::input_script>},
    {"--out", 1, SetPath<&Options::out_dir>},
    {"--report", 1, SetPath<&Options::report>},
    {"--audio-out", 1, SetPath<&Options::audio_out>},
    {"--spu-log", 1, SetPath<&Options::spu_log>},
    {"--digest-log", 1, SetPath<&Options::digest_log>},
    {"--crash-dir", 1, SetPath<&Options::crash_dir>},
    {"--decode-crash", 1, SetPath<&Options::decode_crash>},
    {"--record-input", 1, SetPath<&Options::record_input>},
    {"--load-snapshot", 1, SetPath<&Options::load_snapshot>},
    {"--save-snapshot", 1, SetPath<&Options::save_snapshot>},
    {"--sim-setup", 1, SetPath<&Options::sim_setup>},
    {"--hang-timeout", 1, [](Options& o, std::span<const char* const> a)
     { o.hang_timeout = static_cast<int>(std::strtol(a[0], nullptr, kDecimalBase)); }},
    {"--log-level", 1, [](Options& o, std::span<const char* const> a) { o.log_level = a[0]; }},
    {"--slot", 1, [](Options& o, std::span<const char* const> a)
     { o.save_slot = static_cast<int>(std::strtol(a[0], nullptr, kDecimalBase)); }},
    {"--format", 1, [](Options& o, std::span<const char* const> a) { o.save_format = a[0]; }},
    {"--internal-res", 1,
     [](Options& o, std::span<const char* const> a)
     {
         o.internal_res = static_cast<unsigned>(std::strtoul(a[0], nullptr, kDecimalBase));
         o.internal_res_given = true;
     }},
    {"--soak", 1, [](Options& o, std::span<const char* const> a)
     { o.soak_seed = static_cast<std::uint32_t>(std::strtoul(a[0], nullptr, kDecimalBase)); }},
    {"--seed", 1, [](Options& o, std::span<const char* const> a)
     { o.soak_seed = static_cast<std::uint32_t>(std::strtoul(a[0], nullptr, kDecimalBase)); }},
    {"--turbo", 1, [](Options& o, std::span<const char* const> a)
     { o.turbo = static_cast<unsigned>(std::strtoul(a[0], nullptr, kDecimalBase)); }},
    {"--frames", 1, [](Options& o, std::span<const char* const> a)
     { o.frames = std::strtol(a[0], nullptr, kDecimalBase); }},
    {"--until", 1,
     [](Options& o, std::span<const char* const> a)
     {
         const std::string_view sv = a[0];
         if (sv.starts_with(kUntilImage))
         {
             o.until_image = sv.substr(kUntilImage.size());
         }
     }},
    {"--shot", 1, [](Options& o, std::span<const char* const> a) { o.shots = ParseAnchors(a[0]); }},
    {"--dump-vram", 2,
     [](Options& o, std::span<const char* const> a)
     {
         o.dump_at = ParseAnchors(a[0]);
         o.dump_path = a[1];
     }},
}};

const OptionSpec* FindOption(std::string_view arg)
{
    for (const OptionSpec& spec : kOptionSpecs)
    {
        if (spec.name == arg)
        {
            return &spec;
        }
    }
    return nullptr;
}

void ApplyDefaults(Options& options)
{
    if ((!options.dump_at.empty() || options.headless) && !options.internal_res_given)
    {
        options.internal_res = 1;
    }
    if (options.headless && options.out_dir.empty())
    {
        options.out_dir = "build/observe/run";
    }
    if (options.report.empty() && !options.out_dir.empty())
    {
        options.report = options.out_dir / "report.json";
    }
}

int MatchChoiceString(std::string_view lower, const SettingSpec& spec)
{
    if (spec.id == "video.filter" && lower == "linear")
    {
        return 1;
    }
    if (spec.id == "video.aspect")
    {
        if (lower == "native")
        {
            return 1;
        }
        if (lower == "stretch")
        {
            return 2;
        }
    }
    for (const ChoiceOption& opt : spec.choices)
    {
        if (opt.config_name == lower)
        {
            return opt.value;
        }
    }
    return spec.default_int;
}

int MatchChoiceInt(std::int64_t raw, const SettingSpec& spec)
{
    if (spec.normalize_int != nullptr)
    {
        return spec.normalize_int(raw);
    }
    for (const ChoiceOption& opt : spec.choices)
    {
        if (opt.value == raw)
        {
            return opt.value;
        }
    }
    return spec.default_int;
}

int ParseChoiceFromSpec(toml::node_view<const toml::node> node, const SettingSpec& spec)
{
    if (const auto text = node.value<std::string>())
    {
        return MatchChoiceString(core::LowerAscii(core::TrimAscii(*text)), spec);
    }
    if (const auto raw = node.value<std::int64_t>())
    {
        return MatchChoiceInt(*raw, spec);
    }
    return spec.default_int;
}

int NormalizedIntValue(std::int64_t raw, const SettingSpec& spec)
{
    if (spec.normalize_int != nullptr)
    {
        return spec.normalize_int(raw);
    }
    return static_cast<int>(std::clamp<std::int64_t>(raw, spec.int_min, spec.int_max));
}

void ReadStringOrPathFromToml(toml::node_view<const toml::node> node, const SettingSpec& spec,
                              Settings& out)
{
    if (spec.set_string != nullptr)
    {
        if (const auto text = node.value<std::string>())
        {
            spec.set_string(out, *text);
        }
    }
}

void ReadSettingFromToml(const toml::table& table, const SettingSpec& spec, Settings& out)
{
    const auto node = table[spec.section][spec.key];
    if (!node)
    {
        return;
    }
    if (spec.type == SettingType::Bool && spec.set_bool != nullptr)
    {
        spec.set_bool(out, node.value_or(spec.default_bool));
    }
    else if (spec.type == SettingType::Choice && spec.set_int != nullptr)
    {
        spec.set_int(out, ParseChoiceFromSpec(node, spec));
    }
    else if (spec.type == SettingType::IntRange && spec.set_int != nullptr)
    {
        spec.set_int(out, NormalizedIntValue(node.value_or<std::int64_t>(spec.default_int), spec));
    }
    else if (spec.type == SettingType::FloatRange && spec.set_float != nullptr)
    {
        const float raw =
            static_cast<float>(node.value_or(static_cast<double>(spec.default_float)));
        spec.set_float(out, std::clamp(raw, spec.float_min, spec.float_max));
    }
    else if (spec.type == SettingType::String || spec.type == SettingType::Path)
    {
        ReadStringOrPathFromToml(node, spec, out);
    }
}

toml::table& SubTable(toml::table& table, std::string_view name)
{
    if (!table[name].is_table())
    {
        table.insert_or_assign(name, toml::table{});
    }
    return *table[name].as_table();
}

void WriteChoiceToToml(toml::table& section, const SettingSpec& spec, const Settings& settings)
{
    int value = spec.get_int(settings);
    if (spec.normalize_int != nullptr)
    {
        value = spec.normalize_int(value);
    }
    if (spec.config_as_int)
    {
        section.insert_or_assign(spec.key, static_cast<std::int64_t>(value));
    }
    else
    {
        section.insert_or_assign(spec.key, ChoiceConfigName(spec, value));
    }
}

void WriteSettingToToml(toml::table& table, const SettingSpec& spec, const Settings& settings)
{
    toml::table& section = SubTable(table, spec.section);
    if (spec.type == SettingType::Bool && spec.get_bool != nullptr)
    {
        section.insert_or_assign(spec.key, spec.get_bool(settings));
    }
    else if (spec.type == SettingType::Choice && spec.get_int != nullptr)
    {
        WriteChoiceToToml(section, spec, settings);
    }
    else if (spec.type == SettingType::IntRange && spec.get_int != nullptr)
    {
        const int value = NormalizedIntValue(spec.get_int(settings), spec);
        section.insert_or_assign(spec.key, static_cast<std::int64_t>(value));
    }
    else if (spec.type == SettingType::FloatRange && spec.get_float != nullptr)
    {
        const float value = std::clamp(spec.get_float(settings), spec.float_min, spec.float_max);
        section.insert_or_assign(spec.key, static_cast<double>(value));
    }
    else if ((spec.type == SettingType::String || spec.type == SettingType::Path) &&
             spec.get_string != nullptr)
    {
        section.insert_or_assign(spec.key, spec.get_string(settings));
    }
}

template <typename Fn> bool UpdateSettingsFile(const std::filesystem::path& file, Fn&& mutate)
{
    if (file.empty())
    {
        return false;
    }
    toml::table table;
    std::error_code ec;
    if (std::filesystem::exists(file, ec))
    {
        toml::parse_result parsed = toml::parse_file(file.string());
        if (!parsed)
        {
            core::Log::Warn(
                "settings",
                "\"{}\" is malformed; leaving it untouched, so this change is not saved",
                file.string());
            return false;
        }
        table = std::move(parsed).table();
    }
    std::forward<Fn>(mutate)(table);
    std::ostringstream out;
    out << table << '\n';
    const std::string text = out.str();
    const std::span<const std::uint8_t> bytes(reinterpret_cast<const std::uint8_t*>(text.data()),
                                              text.size());
    std::string error;
    if (!core::WriteFileAtomic(file, bytes, &error))
    {
        core::Log::Warn("settings", "cannot write \"{}\": {}; the setting is not saved",
                        file.string(), error);
        return false;
    }
    return true;
}

bool IsDiscArgument(std::string_view arg)
{
    std::error_code ec;
    const std::filesystem::path path(arg);
    const std::string extension = path.extension().string();
    return extension == ".cue" || extension == ".bin" || extension == ".iso" ||
           std::filesystem::is_directory(path, ec);
}

struct HelpLine
{
    const char* usage;
    const char* group;
    const char* text;
};

constexpr HelpLine kHelp[] = {
    {"[DISC]", "Play", "The disc: a .cue image or a folder of extracted files (default: search)"},
    {"--doctor", "Play", "Print a plain-English environment and disc diagnostic report, then exit"},
    {"save export|import MCR FILE [--slot N] [--format toml|json]", "Play",
     "Export or import a memory card save slot as human-readable TOML or JSON"},
    {"-h, --help", "Play", "Show this help"},
    {"--help-all", "Play", "Show this help with the Developer options"},
    {"--config FILE", "Settings",
     "Read this settings file (default: <name>.toml in your user folder)"},
    {"-v, --verbose", "Settings", "Log one level more; -q, --quiet logs one level less"},
    {"--log-file FILE", "Settings",
     "Write the log here (default: <name>.log in your user folder; the last run is kept as "
     "<name>.previous.log)"},
    {"--vanilla", "Settings",
     "Play the console as it was: ignore the settings file, cheats, fast-forward, rewind, the "
     "intro "
     "fade and suspend states, and keep memory cards in memory unless BOF3_SAVE_DIR names a "
     "folder. "
     "Switches after it still apply"},
    {"--headless", "Developer", "Run without a window or sound, at 1x (default: off)"},
    {"--offscreen", "Developer", "Use the SDL offscreen video driver (silent, no visible window)"},
    {"--no-audio-output", "Developer", "Alias for --mute-audio"},
    {"--unthrottled", "Developer", "Run windowed simulation uncapped without 60 Hz frame pacing"},
    {"--ui-open NAME", "Developer",
     "Draw an overlay surface over gameplay (menu, saves, radial, console, toast)"},
    {"--turbo N", "Developer",
     "Step N VBlanks per tick (2..8) with the sound sped up to match; ignored with --vanilla"},
    {"--frames N", "Developer", "Stop after N VBlanks (default: run until closed)"},
    {"--until image:NAME", "Developer", "Stop when that program image loads"},
    {"--seed SEED", "Developer", "Press random buttons from this seed (--soak is the same)"},
    {"--input FILE", "Developer",
     "Play the route FILE (press, hold, wait statements; see docs/routes.md)"},
    {"--shot V[,V...]", "Developer",
     "Save a screenshot at these VBlanks; V may be image:NAME+N or display:K+N"},
    {"--vram-dump", "Developer", "Save the whole VRAM as a PNG at the end"},
    {"--dump-vram V[,V...] FILE", "Developer",
     "Write the VRAM at these VBlanks (as --shot; {} in FILE becomes each V), then exit"},
    {"--out DIR", "Developer", "Folder for screenshots and the report"},
    {"--audio-out FILE", "Developer",
     "Write the game's sound to this WAV, in step with the VBlanks, instead of a sound device"},
    {"--spu-log FILE", "Developer",
     "Write every SPU register write as VBLANK OFFSET VALUE lines (hex), for comparing sound"},
    {"--digest-log FILE", "Developer",
     "Write per-VBlank 64-bit state digests (RAM, scratchpad, VRAM, SPU RAM, audio PCM) and the "
     "display-enable bit as TSV"},
    {"--report FILE", "Developer", "Write a JSON summary of the run"},
    {"--crash-dir DIR", "Developer", "Folder for flight-recorder crash bundles"},
    {"--decode-crash PATH", "Developer", "Decode a crash bundle or backtrace.txt using symbols"},
    {"--record-input FILE", "Developer",
     "Save the session's VBlank pad input script on clean exit"},
    {"--load-snapshot FILE", "Developer", "Restore a snapshot file right after boot"},
    {"--save-snapshot FILE", "Developer", "Write a snapshot file on clean exit"},
    {"--sim-setup FILE", "Developer",
     "Apply a TOML simulation setup file after boot (non-Release builds only)"},
    {"--hang-timeout N", "Developer",
     "Seconds without a VBlank before dumping a hang bundle (default: 20, 0 disables)"},
    {"--list-missing", "Developer", "List game functions with no native code, then exit"},
    {"--load-only", "Developer", "Stop after loading the executable"},
};

std::string FormatHelpLine(std::string_view text, std::string_view config_name)
{
    std::string out(text);
    constexpr std::string_view kPlaceholder = "<name>";
    for (std::size_t pos = out.find(kPlaceholder); pos != std::string::npos;
         pos = out.find(kPlaceholder, pos + config_name.size()))
    {
        out.replace(pos, kPlaceholder.size(), config_name);
    }
    return out;
}

void AppendHelpGroup(std::string& text, std::string_view group, std::string_view config_name)
{
    text += "\n" + std::string(group) + ":\n";
    for (const HelpLine& line : kHelp)
    {
        if (std::string_view(line.group) == group)
        {
            text +=
                std::format("  {}\n      {}\n", line.usage, FormatHelpLine(line.text, config_name));
        }
    }
    for (const SettingSpec& spec : SettingsTable())
    {
        if (!spec.cli_flag.empty() && spec.cli_group == group)
        {
            text += std::format("  {}\n      {}\n", spec.cli_usage,
                                FormatHelpLine(spec.help, config_name));
        }
    }
}

}

std::string HelpText(bool all, const Game& game)
{
    std::string text =
        std::format("Usage: {} [options] [DISC]\n\nPlay {} ({}) from your own disc.\n",
                    game.config_name, game.title, game.region);
    for (const std::string_view group : {"Play", "Settings", "Developer"})
    {
        if (group == "Developer" && !all)
        {
            continue;
        }
        AppendHelpGroup(text, group, game.config_name);
    }
    text +=
        std::format("\nExamples:\n  {} \"{} ({}).cue\"\n  {} ~/games/{}-files\n", game.config_name,
                    game.title, game.region, game.config_name, game.config_name);
    return text;
}

namespace
{
int ParseSaveSubcommand(int argc, char** argv, Options& options)
{
    if (argc < 2 || std::string_view(argv[1]) != "save")
    {
        return 1;
    }
    int i = 2;
    if (i < argc)
    {
        options.save_cmd = argv[i++];
    }
    if (i < argc && !std::string_view(argv[i]).starts_with("-"))
    {
        options.save_mcr = argv[i++];
    }
    if (i < argc && !std::string_view(argv[i]).starts_with("-"))
    {
        options.save_io = argv[i++];
    }
    return i;
}
} // namespace

Options ParseOptions(int argc, char** argv)
{
    Options options;
    for (int i = ParseSaveSubcommand(argc, argv, options); i < argc; ++i)
    {
        const std::string_view arg = argv[i];
        if (const OptionSpec* spec = FindOption(arg))
        {
            if (i + spec->arity < argc)
            {
                spec->apply(options, std::span<const char* const>(
                                         argv + i + 1, static_cast<std::size_t>(spec->arity)));
                i += spec->arity;
            }
            continue;
        }
        if (!arg.starts_with("-") && IsDiscArgument(arg))
        {
            options.disc = arg;
        }
    }

    ApplyDefaults(options);
    return options;
}

Settings ReadSettings(const std::filesystem::path& file)
{
    std::error_code ec;
    if (file.empty() || !std::filesystem::exists(file, ec))
    {
        return {};
    }

    toml::parse_result parsed = toml::parse_file(file.string());
    if (!parsed)
    {
        const std::string reason(parsed.error().description());
        core::Log::Warn("settings", "cannot read \"{}\": {}; using the defaults", file.string(),
                        reason);
        return {};
    }
    const toml::table& table = parsed.table();
    Settings out;
    for (const SettingSpec& spec : SettingsTable())
    {
        ReadSettingFromToml(table, spec, out);
    }
    if (!table["video"]["metrics_hud_mode"].value<std::int64_t>().has_value())
    {
        out.metrics_hud_mode = out.show_fps ? 1 : 0;
    }
    out.show_fps = (out.metrics_hud_mode > 0);
    return out;
}

bool SaveDiscSetting(const std::filesystem::path& file, const std::filesystem::path& disc)
{
    return !disc.empty() &&
           UpdateSettingsFile(
               file, [&](toml::table& table)
               { SubTable(table, "disc").insert_or_assign("path", disc.generic_string()); });
}

bool SaveWindowSize(const std::filesystem::path& file, unsigned width, unsigned height)
{
    return width != 0 && height != 0 &&
           UpdateSettingsFile(
               file,
               [&](toml::table& table)
               {
                   toml::table& window = SubTable(table, "window");
                   window.insert_or_assign("width", static_cast<std::int64_t>(width));
                   window.insert_or_assign("height", static_cast<std::int64_t>(height));
               });
}

bool SaveSettings(const std::filesystem::path& file, const Settings& settings)
{
    Settings normalized = settings;
    constexpr int kMaxHudMode = 2;
    const int hud_mode = (normalized.metrics_hud_mode == 0 && normalized.show_fps)
                             ? 1
                             : std::clamp(normalized.metrics_hud_mode, 0, kMaxHudMode);
    normalized.metrics_hud_mode = hud_mode;
    normalized.show_fps = (hud_mode > 0);
    return UpdateSettingsFile(file,
                              [&](toml::table& table)
                              {
                                  for (const SettingSpec& spec : SettingsTable())
                                  {
                                      if (spec.save_in_bulk)
                                      {
                                          WriteSettingToToml(table, spec, normalized);
                                      }
                                  }
                              });
}

bool UpdateConfigSection(const std::filesystem::path& file, std::string_view section,
                         std::string_view section_toml)
{
    toml::parse_result parsed_section = toml::parse(section_toml);
    if (!parsed_section)
    {
        return false;
    }
    toml::table section_table = std::move(parsed_section).table();
    return UpdateSettingsFile(file, [&](toml::table& table)
                              { table.insert_or_assign(section, std::move(section_table)); });
}

std::filesystem::path ResolveConfigPath(const Options& options,
                                        const std::filesystem::path& settings_dir,
                                        std::string_view config_name)
{
    if (!options.config.empty())
    {
        return options.config;
    }
    return settings_dir / config_name;
}

unsigned EffectiveInternalRes(const Options& options, const Settings& settings)
{
    if (options.internal_res_given)
    {
        return options.internal_res;
    }

    return !options.dump_at.empty() || options.headless ? 1U : settings.internal_res;
}

bool EffectiveFastCdLoad(const Options& options, const Settings& settings) noexcept
{
    return options.fast_cd_load || settings.fast_cd_load;
}

std::vector<std::filesystem::path> DiscCandidates(const Options& options, const Settings& settings,
                                                  const std::filesystem::path& exe_dir,
                                                  const std::filesystem::path& current_dir)
{
    return {options.disc, exe_dir, current_dir, settings.disc};
}

}
