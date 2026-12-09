#include "engine/options.h"

#include "core/clock.h"
#include "core/fs.h"
#include "core/log.h"
#include "core/strings.h"
#include "engine/feature_config.h"
#include "engine/settings_table.h"
#include "machine/game.h"

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <optional>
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
    std::string_view short_name;
    std::string_view usage;
    std::string_view group;
    std::string_view help;
    int arity = 0;
    void (*apply)(Options& options, std::span<const char* const> args) = nullptr;
};

void ApplySaveCommand(Options& o, std::string_view cmd, std::span<const char* const> a)
{
    o.save_cmd = cmd;
    o.save_mcr = a[0];
    o.save_io = a[1];
}

constexpr OptionSpec kOptionSpecs[] = {
    {"", "", "[DISC]", "Play",
     "The disc: a .cue image or a folder of extracted files (default: search)", 0, nullptr},
    {"--help", "-h", "-h, --help", "Play", "Show this help", 0, SetFlag<&Options::help>},
    {"--help-all", "", "--help-all", "Play", "Show this help with the Developer options", 0,
     SetFlag<&Options::help_all>},
    {"--version", "-V", "-V, --version", "Play", "Print version and build info, then exit", 0,
     SetFlag<&Options::version>},
    {"--doctor", "", "--doctor", "Play",
     "Print a plain-English environment and disc diagnostic report, then exit", 0,
     SetFlag<&Options::doctor>},
    {"--save-export", "", "--save-export MCR FILE", "Play",
     "Export a memory card save slot as human-readable TOML or JSON", 2,
     [](Options& o, std::span<const char* const> a) { ApplySaveCommand(o, "export", a); }},
    {"--save-import", "", "--save-import MCR FILE", "Play",
     "Import a TOML or JSON save file into a memory card slot", 2,
     [](Options& o, std::span<const char* const> a) { ApplySaveCommand(o, "import", a); }},
    {"--slot", "", "--slot N", "Play",
     "Memory card slot for --save-export / --save-import (default: 0 auto-picks)", 1,
     [](Options& o, std::span<const char* const> a)
     { o.save_slot = static_cast<int>(std::strtol(a[0], nullptr, kDecimalBase)); }},
    {"--format", "", "--format FMT", "Play",
     "Format for --save-export / --save-import (toml or json)", 1,
     [](Options& o, std::span<const char* const> a) { o.save_format = a[0]; }},
    {"--config", "", "--config FILE", "Settings",
     "Read this settings file (default: <name>.toml in your user folder)", 1,
     SetPath<&Options::config>},
    {"--set", "", "--set KEY=VALUE", "Settings",
     "Override any setting key for this run (e.g. --set video.aspect=crop_16_9)", 1,
     [](Options& o, std::span<const char* const> a) { o.set_overrides.emplace_back(a[0]); }},
    {"--fullscreen", "", "--fullscreen", "Settings", "Start in borderless fullscreen", 0,
     [](Options& o, std::span<const char* const>) { o.fullscreen_override = true; }},
    {"--windowed", "", "--windowed", "Settings", "Start in a window", 0,
     [](Options& o, std::span<const char* const>) { o.fullscreen_override = false; }},
    {"--verbose", "-v", "-v, --verbose", "Settings",
     "Log one level more; -q, --quiet logs one level less", 0,
     [](Options& o, std::span<const char* const>) { ++o.verbosity; }},
    {"--quiet", "-q", "", "Settings", "", 0,
     [](Options& o, std::span<const char* const>) { --o.verbosity; }},
    {"--log-file", "", "--log-file FILE", "Settings",
     "Write the log here (default: <name>.log beside the binary; rotated to <name>.previous.log)",
     1, SetPath<&Options::log_file>},
    {"--vanilla", "", "--vanilla", "Settings",
     "Play the console as it was: ignore the settings file, cheats, fast-forward, rewind, the "
     "intro fade and suspend states, and keep memory cards in memory unless BOF3_SAVE_DIR names a "
     "folder. Switches after it still apply",
     0, SetFlag<&Options::vanilla>},
    {"--headless", "", "--headless", "Developer",
     "Run without a window or sound, at 1x (default: off)", 0, SetFlag<&Options::headless>},
    {"--offscreen", "", "--offscreen", "Developer",
     "Use the SDL offscreen video driver (silent, no visible window)", 0,
     SetFlag<&Options::offscreen>},
    {"--unthrottled", "", "--unthrottled", "Developer",
     "Run windowed simulation uncapped without 60 Hz frame pacing", 0,
     SetFlag<&Options::unthrottled>},
    {"--ui-open", "", "--ui-open NAME", "Developer",
     "Draw an overlay surface over gameplay (menu, saves, radial, console, toast)", 1,
     [](Options& o, std::span<const char* const> a) { o.ui_open = a[0]; }},
#if BOF3_FEATURE_FAST_FORWARD
    {"--turbo", "", "--turbo N", "Developer",
     "Step N VBlanks per tick (2..8) with the sound sped up to match; ignored with --vanilla", 1,
     [](Options& o, std::span<const char* const> a)
     { o.turbo = static_cast<unsigned>(std::strtoul(a[0], nullptr, kDecimalBase)); }},
#endif
    {"--frames", "", "--frames N", "Developer", "Stop after N VBlanks (default: run until closed)",
     1, [](Options& o, std::span<const char* const> a)
     { o.frames = std::strtol(a[0], nullptr, kDecimalBase); }},
    {"--until", "", "--until image:NAME", "Developer", "Stop when that program image loads", 1,
     [](Options& o, std::span<const char* const> a)
     {
         const std::string_view sv = a[0];
         if (sv.starts_with(kUntilImage))
         {
             o.until_image = sv.substr(kUntilImage.size());
         }
     }},
    {"--seed", "", "--seed SEED", "Developer", "Press random buttons from this seed", 1,
     [](Options& o, std::span<const char* const> a)
     { o.soak_seed = static_cast<std::uint32_t>(std::strtoul(a[0], nullptr, kDecimalBase)); }},
    {"--input", "", "--input FILE", "Developer",
     "Play the route FILE (press, hold, wait statements; see docs/routes.md)", 1,
     SetPath<&Options::input_script>},
    {"--shot", "", "--shot V[,V...]", "Developer",
     "Save a screenshot at these VBlanks; V may be image:NAME+N or display:K+N", 1,
     [](Options& o, std::span<const char* const> a) { o.shots = core::ParseAnchorList(a[0]); }},
    {"--vram-dump", "", "--vram-dump", "Developer", "Save the whole VRAM as a PNG at the end", 0,
     SetFlag<&Options::vram_dump>},
    {"--dump-vram", "", "--dump-vram V[,V...] FILE", "Developer",
     "Write the VRAM at these VBlanks (as --shot; {} in FILE becomes each V), then exit", 2,
     [](Options& o, std::span<const char* const> a)
     {
         o.dump_at = core::ParseAnchorList(a[0]);
         o.dump_path = a[1];
     }},
    {"--out", "", "--out DIR", "Developer", "Folder for screenshots and the report", 1,
     SetPath<&Options::out_dir>},
    {"--audio-out", "", "--audio-out FILE", "Developer",
     "Write the game's sound to this WAV, in step with the VBlanks, instead of a sound device", 1,
     SetPath<&Options::audio_out>},
    {"--spu-log", "", "--spu-log FILE", "Developer",
     "Write every SPU register write as VBLANK OFFSET VALUE lines (hex), for comparing sound", 1,
     SetPath<&Options::spu_log>},
    {"--digest-log", "", "--digest-log FILE", "Developer",
     "Write per-VBlank 64-bit state digests (RAM, scratchpad, VRAM, SPU RAM, audio PCM) and the "
     "display-enable bit as TSV",
     1, SetPath<&Options::digest_log>},
    {"--report", "", "--report FILE", "Developer", "Write a JSON summary of the run", 1,
     SetPath<&Options::report>},
#if BOF3_FEATURE_CRASH_RECORDER
    {"--crash-dir", "", "--crash-dir DIR", "Developer", "Folder for flight-recorder crash bundles",
     1, SetPath<&Options::crash_dir>},
    {"--decode-crash", "", "--decode-crash PATH", "Developer",
     "Decode a crash bundle or backtrace.txt using symbols", 1, SetPath<&Options::decode_crash>},
#endif
    {"--record-input", "", "--record-input FILE", "Developer",
     "Save the session's VBlank pad input script on clean exit", 1,
     SetPath<&Options::record_input>},
    {"--load-snapshot", "", "--load-snapshot FILE", "Developer",
     "Restore a snapshot file right after boot", 1, SetPath<&Options::load_snapshot>},
    {"--save-snapshot", "", "--save-snapshot FILE", "Developer",
     "Write a snapshot file on clean exit", 1, SetPath<&Options::save_snapshot>},
    {"--sim-setup", "", "--sim-setup FILE", "Developer",
     "Apply a TOML simulation setup file after boot (non-Release builds only)", 1,
     SetPath<&Options::sim_setup>},
#if BOF3_FEATURE_CRASH_RECORDER
    {"--hang-timeout", "", "--hang-timeout N", "Developer",
     "Seconds without a VBlank before dumping a hang bundle (default: 20, 0 disables)", 1,
     [](Options& o, std::span<const char* const> a)
     { o.hang_timeout = static_cast<int>(std::strtol(a[0], nullptr, kDecimalBase)); }},
#endif
    {"--list-missing", "", "--list-missing", "Developer",
     "List game functions with no native code, then exit", 0, SetFlag<&Options::list_missing>},
    {"--load-only", "", "--load-only", "Developer", "Stop after loading the executable", 0,
     SetFlag<&Options::load_only>},
};

const OptionSpec* FindOption(std::string_view arg)
{
    for (const OptionSpec& spec : kOptionSpecs)
    {
        if ((!spec.name.empty() && spec.name == arg) ||
            (!spec.short_name.empty() && spec.short_name == arg))
        {
            return &spec;
        }
    }
    return nullptr;
}

std::size_t EditDistance(std::string_view a, std::string_view b)
{
    std::vector<std::size_t> dp(b.size() + 1U);
    for (std::size_t j = 0U; j <= b.size(); ++j)
    {
        dp[j] = j;
    }
    for (std::size_t i = 0U; i < a.size(); ++i)
    {
        std::size_t prev = dp[0U];
        dp[0U] = i + 1U;
        for (std::size_t j = 0U; j < b.size(); ++j)
        {
            const std::size_t next = dp[j + 1U];
            const std::size_t cost = a[i] == b[j] ? 0U : 1U;
            dp[j + 1U] = std::min({next + 1U, dp[j] + 1U, prev + cost});
            prev = next;
        }
    }
    return dp[b.size()];
}

void ConsiderNearestFlag(std::string_view target, std::string_view candidate,
                         std::size_t& best_dist, std::string_view& best_flag)
{
    if (candidate.empty())
    {
        return;
    }
    const std::size_t dist = EditDistance(target, candidate);
    if (dist < best_dist)
    {
        best_dist = dist;
        best_flag = candidate;
    }
}

std::string FormatUnknownOptionError(std::string_view flag)
{
    constexpr std::size_t kMinNearestThreshold = 3U;
    const std::size_t max_dist = std::max(kMinNearestThreshold, flag.size() / 2U);
    std::size_t best_dist = max_dist + 1U;
    std::string_view best_flag;
    for (const OptionSpec& spec : kOptionSpecs)
    {
        ConsiderNearestFlag(flag, spec.name, best_dist, best_flag);
        ConsiderNearestFlag(flag, spec.short_name, best_dist, best_flag);
    }
    for (const SettingSpec& spec : SettingsTable())
    {
        ConsiderNearestFlag(flag, spec.cli_flag, best_dist, best_flag);
    }
    if (!best_flag.empty())
    {
        return std::format(R"(unknown option "{}"; did you mean "{}"?)", flag, best_flag);
    }
    return std::format(R"(unknown option "{}"; try --help)", flag);
}

std::optional<bool> ParseBoolText(std::string_view text)
{
    const std::string lower = core::LowerAscii(core::TrimAscii(text));
    if (lower == "true" || lower == "1" || lower == "yes" || lower == "on")
    {
        return true;
    }
    if (lower == "false" || lower == "0" || lower == "no" || lower == "off")
    {
        return false;
    }
    return std::nullopt;
}

struct SettingOptionBinding
{
    std::string_view id;
    void (*sync)(Options&, std::string_view);
};

constexpr SettingOptionBinding kSettingOptionBindings[] = {
    {"disc.path", [](Options& o, std::string_view sv) { o.disc = sv; }},
    {"log.level", [](Options& o, std::string_view sv) { o.log_level = sv; }},
    {"log.channels",
     [](Options& o, std::string_view sv)
     {
         if (!o.log_channels.empty())
         {
             o.log_channels += ',';
         }
         o.log_channels += sv;
     }},
    {"video.internal_res",
     [](Options& o, std::string_view sv)
     {
         unsigned res = 0U;
         (void)std::from_chars(sv.data(), sv.data() + sv.size(), res);
         o.internal_res = res;
         o.internal_res_given = true;
     }},
    {"video.metrics_hud_mode",
     [](Options& o, std::string_view sv)
     {
         int mode = 0;
         (void)std::from_chars(sv.data(), sv.data() + sv.size(), mode);
         o.hud_mode = mode;
     }},
    {"video.ui_theme", [](Options& o, std::string_view sv)
     { o.ui_theme = core::LowerAscii(sv) == "neutral" ? 1 : 0; }},
    {"audio.mute_output",
     [](Options& o, std::string_view sv) { o.mute_audio = ParseBoolText(sv).value_or(true); }},
    {"gameplay.fast_cd_load",
     [](Options& o, std::string_view sv) { o.fast_cd_load = ParseBoolText(sv).value_or(true); }},
    {"gameplay.fast_story",
     [](Options& o, std::string_view sv) { o.fast_story = ParseBoolText(sv).value_or(true); }},
    {"gameplay.developer_mode",
     [](Options& o, std::string_view sv) { o.dev_mode = ParseBoolText(sv).value_or(true); }},
};

void SyncSettingOptionFields(Options& o, const SettingSpec& spec, const char* value)
{
    const std::string_view sv(value);
    for (const SettingOptionBinding& binding : kSettingOptionBindings)
    {
        if (binding.id == spec.id)
        {
            binding.sync(o, sv);
            break;
        }
    }
    if (spec.id != "log.channels")
    {
        o.set_overrides.push_back(std::format("{}={}", spec.id, sv));
    }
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
#if BOF3_FEATURE_VIDEO_FILTERS
    if (spec.id == "video.filter" && lower == "linear")
    {
        return 1;
    }
#endif
#if BOF3_FEATURE_WIDESCREEN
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
#endif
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
    if (!spec.config_as_int && value == spec.default_int)
    {
        if (const auto existing = section[spec.key].value<std::string>())
        {
            const std::string lower = core::LowerAscii(core::TrimAscii(*existing));
            const bool known = std::ranges::any_of(spec.choices, [&lower](const ChoiceOption& c)
                                                   { return c.config_name == lower; });
            if (!known)
            {
                return;
            }
        }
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
    for (const OptionSpec& spec : kOptionSpecs)
    {
        if (spec.group == group && !spec.usage.empty())
        {
            text +=
                std::format("  {}\n      {}\n", spec.usage, FormatHelpLine(spec.help, config_name));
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

} // namespace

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
bool ApplyOptionSpecSwitch(const OptionSpec& spec, std::string_view flag,
                           std::optional<std::string> inline_val, int& idx, int argc, char** argv,
                           Options& options)
{
    if (inline_val.has_value())
    {
        if (spec.arity != 1)
        {
            options.parse_error = std::format("option \"{}\" does not take a value", flag);
            return false;
        }
        const char* val_ptr = inline_val->c_str();
        spec.apply(options, std::span<const char* const>(&val_ptr, 1U));
        return true;
    }
    if (idx + spec.arity >= argc)
    {
        options.parse_error = std::format("option \"{}\" requires an argument", flag);
        return false;
    }
    if (spec.apply != nullptr)
    {
        spec.apply(options, std::span<const char* const>(argv + idx + 1,
                                                         static_cast<std::size_t>(spec.arity)));
    }
    idx += spec.arity;
    return true;
}

bool ApplySettingCliSwitch(const SettingSpec& spec, std::string_view flag,
                           std::optional<std::string> inline_val, int& idx, int argc, char** argv,
                           Options& options)
{
    if (spec.type == SettingType::Bool)
    {
        const char* raw = inline_val.has_value() ? inline_val->c_str() : "true";
        if (!ParseBoolText(raw).has_value())
        {
            options.parse_error = std::format(R"(invalid boolean "{}" for "{}")", raw, flag);
            return false;
        }
        SyncSettingOptionFields(options, spec, raw);
        return true;
    }
    if (inline_val.has_value())
    {
        SyncSettingOptionFields(options, spec, inline_val->c_str());
        return true;
    }
    if (idx + 1 >= argc)
    {
        options.parse_error = std::format("option \"{}\" requires an argument", flag);
        return false;
    }
    SyncSettingOptionFields(options, spec, argv[++idx]);
    return true;
}

bool ParseSingleArg(int& idx, int argc, char** argv, Options& options)
{
    const std::string_view arg = argv[idx];
    std::string_view flag = arg;
    std::optional<std::string> inline_val;
    if (arg.starts_with("--"))
    {
        if (const std::size_t eq = arg.find('='); eq != std::string_view::npos)
        {
            flag = arg.substr(0U, eq);
            inline_val = std::string(arg.substr(eq + 1U));
        }
    }
    if (const OptionSpec* spec = FindOption(flag))
    {
        return ApplyOptionSpecSwitch(*spec, flag, std::move(inline_val), idx, argc, argv, options);
    }
    if (const SettingSpec* setting = FindSettingByCliFlag(flag))
    {
        return ApplySettingCliSwitch(*setting, flag, std::move(inline_val), idx, argc, argv,
                                     options);
    }
    if (arg.starts_with('-'))
    {
        options.parse_error = FormatUnknownOptionError(flag);
        return false;
    }
    if (IsDiscArgument(arg))
    {
        options.disc = arg;
    }
    return true;
}
} // namespace

Options ParseOptions(int argc, char** argv)
{
    Options options;
    for (int i = 1; i < argc; ++i)
    {
        if (!ParseSingleArg(i, argc, argv, options))
        {
            break;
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
#if BOF3_FEATURE_HUD
    if (!table["video"]["metrics_hud_mode"].value<std::int64_t>().has_value())
    {
        out.metrics_hud_mode = out.show_fps ? 1 : 0;
    }
    out.show_fps = (out.metrics_hud_mode > 0);
#endif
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

namespace
{
const SettingSpec* FindSettingByKeyOrSection(std::string_view key)
{
    if (const SettingSpec* exact = FindSetting(key))
    {
        return exact;
    }
    for (const SettingSpec& spec : SettingsTable())
    {
        if (key.size() == spec.section.size() + 1U + spec.key.size() &&
            key.starts_with(spec.section) && key[spec.section.size()] == '.' &&
            key.ends_with(spec.key))
        {
            return &spec;
        }
    }
    return nullptr;
}

bool SetAssignmentError(std::string* error_out, std::string message)
{
    if (error_out != nullptr)
    {
        *error_out = std::move(message);
    }
    return false;
}

bool AssignChoiceIntValue(const SettingSpec& spec, std::int64_t num, std::string_view trimmed,
                          Settings& settings, std::string* error_out)
{
    if (spec.normalize_int != nullptr)
    {
        spec.set_int(settings, spec.normalize_int(num));
        return true;
    }
    for (const ChoiceOption& opt : spec.choices)
    {
        if (opt.value == num)
        {
            spec.set_int(settings, opt.value);
            return true;
        }
    }
    return SetAssignmentError(error_out,
                              std::format(R"(invalid choice "{}" for "{}")", trimmed, spec.id));
}

bool AssignChoiceValue(const SettingSpec& spec, std::string_view trimmed, Settings& settings,
                       std::string* error_out)
{
    std::int64_t num = 0;
    const auto [ptr, ec] = std::from_chars(trimmed.data(), trimmed.data() + trimmed.size(), num);
    if (ec == std::errc{} && ptr == trimmed.data() + trimmed.size())
    {
        return AssignChoiceIntValue(spec, num, trimmed, settings, error_out);
    }
    const std::string lower = core::LowerAscii(trimmed);
    for (const ChoiceOption& opt : spec.choices)
    {
        if (core::LowerAscii(opt.config_name) == lower || core::LowerAscii(opt.label) == lower)
        {
            spec.set_int(settings, opt.value);
            return true;
        }
    }
    return SetAssignmentError(error_out,
                              std::format(R"(unknown choice "{}" for "{}")", trimmed, spec.id));
}

bool AssignScalarValue(const SettingSpec& spec, std::string_view trimmed, Settings& settings,
                       std::string* error_out)
{
    if (spec.type == SettingType::Bool && spec.set_bool != nullptr)
    {
        const auto parsed = ParseBoolText(trimmed);
        if (!parsed)
        {
            return SetAssignmentError(
                error_out, std::format(R"(invalid boolean "{}" for "{}")", trimmed, spec.id));
        }
        spec.set_bool(settings, *parsed);
        return true;
    }
    if (spec.type == SettingType::IntRange && spec.set_int != nullptr)
    {
        std::int64_t num = 0;
        const auto [ptr, ec] =
            std::from_chars(trimmed.data(), trimmed.data() + trimmed.size(), num);
        if (ec != std::errc{} || ptr != trimmed.data() + trimmed.size())
        {
            return SetAssignmentError(
                error_out,
                std::format(R"(expected integer for "{}" (got "{}"))", spec.id, trimmed));
        }
        spec.set_int(settings, NormalizedIntValue(num, spec));
        return true;
    }
    const std::string copy(trimmed);
    char* end = nullptr;
    const float val = std::strtof(copy.c_str(), &end);
    if (copy.empty() || end != copy.c_str() + copy.size() || spec.set_float == nullptr)
    {
        return SetAssignmentError(
            error_out, std::format(R"(expected number for "{}" (got "{}"))", spec.id, trimmed));
    }
    spec.set_float(settings, std::clamp(val, spec.float_min, spec.float_max));
    return true;
}
} // namespace

bool ApplySettingAssignment(Settings& settings, std::string_view assignment, std::string* error_out)
{
    const std::size_t eq = assignment.find('=');
    if (eq == std::string_view::npos)
    {
        return SetAssignmentError(error_out,
                                  std::format(R"(expected KEY=VALUE (got "{}"))", assignment));
    }
    const std::string_view key = core::TrimAscii(assignment.substr(0U, eq));
    const std::string_view raw_val = assignment.substr(eq + 1U);
    const std::string_view trimmed = core::TrimAscii(raw_val);
    const SettingSpec* spec = FindSettingByKeyOrSection(key);
    if (spec == nullptr)
    {
        return SetAssignmentError(error_out, std::format(R"(unknown setting "{}")", key));
    }
    if (spec->type == SettingType::Choice && spec->set_int != nullptr)
    {
        return AssignChoiceValue(*spec, trimmed, settings, error_out);
    }
    if ((spec->type == SettingType::String || spec->type == SettingType::Path) &&
        spec->set_string != nullptr)
    {
        spec->set_string(settings, std::string(raw_val));
        return true;
    }
    return AssignScalarValue(*spec, trimmed, settings, error_out);
}

bool ApplyCliSettingOverrides(const Options& options, Settings& settings, std::string* error_out)
{
    bool ok = true;
    if (options.fullscreen_override.has_value())
    {
        settings.fullscreen = *options.fullscreen_override;
    }
    for (const std::string& assignment : options.set_overrides)
    {
        std::string err;
        if (!ApplySettingAssignment(settings, assignment, &err))
        {
            if (error_out != nullptr)
            {
                *error_out = err;
            }
            ok = false;
        }
    }
    settings.show_fps = (settings.metrics_hud_mode > 0);
    return ok;
}

std::filesystem::path ResolveConfigPath(const Options& options,
                                        const std::filesystem::path& settings_dir,
                                        std::string_view config_name)
{
    if (!options.config.empty())
    {
        return options.config;
    }
    if (settings_dir.empty() || config_name.empty())
    {
        return {};
    }
    if (config_name.ends_with(".toml"))
    {
        return settings_dir / config_name;
    }
    return settings_dir / std::format("{}.toml", config_name);
}

unsigned EffectiveInternalRes(const Options& options, const Settings& settings)
{
#if !BOF3_FEATURE_VIDEO_FILTERS
    (void)options;
    (void)settings;
    return 1U;
#else
    if (options.internal_res_given)
    {
        return options.internal_res;
    }

    return !options.dump_at.empty() || options.headless ? 1U : settings.internal_res;
#endif
}

bool EffectiveFastCdLoad(const Options& options, const Settings& settings) noexcept
{
#if !BOF3_FEATURE_FAST_CD_LOAD
    (void)options;
    (void)settings;
    return false;
#else
    return options.fast_cd_load || settings.fast_cd_load;
#endif
}

std::vector<std::filesystem::path> DiscCandidates(const Options& options, const Settings& settings,
                                                  const std::filesystem::path& exe_dir,
                                                  const std::filesystem::path& current_dir)
{
    return {options.disc, exe_dir, current_dir, settings.disc};
}

}
