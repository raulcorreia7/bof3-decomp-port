#include "engine/options.h"

#include "core/fs.h"
#include "core/log.h"
#include "core/strings.h"
#include "engine/cheats.h"
#include "engine/keybindings.h"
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

constexpr std::array<OptionSpec, 48> kOptionSpecs = {{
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
    {"--hud-mode", 1, [](Options& o, std::span<const char* const> a)
     { o.hud_mode = static_cast<int>(std::strtol(a[0], nullptr, kDecimalBase)); }},
    {"--ui-backend", 1, [](Options& o, std::span<const char* const> a)
     { o.ui_backend = core::LowerAscii(a[0]) == "native" ? 1 : 0; }},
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

unsigned PositiveSetting(toml::node_view<const toml::node> node)
{
    const std::int64_t raw = node.value_or<std::int64_t>(0);
    return raw > 0 ? static_cast<unsigned>(raw) : 0U;
}

int ParseChoice(toml::node_view<const toml::node> node, std::span<const std::string_view> names,
                int fallback)
{
    if (const auto text = node.value<std::string>())
    {
        const std::string lower = core::LowerAscii(core::TrimAscii(*text));
        for (std::size_t i = 0; i < names.size(); ++i)
        {
            if (names[i] == lower)
            {
                return static_cast<int>(i);
            }
        }
    }
    if (const auto raw = node.value<std::int64_t>())
    {
        if (*raw >= 0 && static_cast<std::size_t>(*raw) < names.size())
        {
            return static_cast<int>(*raw);
        }
    }
    return fallback;
}

unsigned NormalizeFastForwardSpeed(std::int64_t value)
{
    constexpr unsigned kSpeed2x = 2U;
    constexpr unsigned kSpeed3x = 3U;
    constexpr unsigned kSpeed4x = 4U;
    constexpr std::int64_t kSpeed4xMax = 6;
    if (value <= 0)
    {
        return kUncappedFastForwardSpeed;
    }
    if (std::cmp_less_equal(value, kSpeed2x))
    {
        return kSpeed2x;
    }
    if (std::cmp_equal(value, kSpeed3x))
    {
        return kSpeed3x;
    }
    if (value <= kSpeed4xMax)
    {
        return kSpeed4x;
    }
    return kMaxFastForwardSpeed;
}

constexpr std::array<std::string_view, 3> kAspectNames = {"display", "native", "fill"};
constexpr std::array<std::string_view, 3> kDitherNames = {"auto", "off", "on"};
constexpr std::array<std::string_view, 3> kVsyncNames = {"auto", "off", "on"};
constexpr std::array<std::string_view, 3> kTex3dFilterNames = {"nearest", "bilinear",
                                                               "sharp_bilinear"};
constexpr std::array<std::string_view, 4> kPresentShaderNames = {"sharp_bilinear", "nearest",
                                                                 "crt_scanline", "lcd_grid"};
constexpr std::array<std::string_view, 4> kPostShaderNames = {"off", "scanlines", "crt", "lcd"};
constexpr std::array<std::string_view, 3> kAudioLatencyNames = {"low", "balanced", "safe"};
constexpr std::array<std::string_view, 4> kHudCornerNames = {"top_left", "top_right", "bottom_left",
                                                             "bottom_right"};
constexpr std::array<std::string_view, 2> kUiBackendNames = {"imgui", "native"};
constexpr std::array<std::string_view, 4> kGlyphStyleNames = {"auto", "playstation", "xbox",
                                                              "switch"};

std::string_view NameOrFirst(std::span<const std::string_view> names, int index)
{
    const auto idx = (index >= 0 && static_cast<std::size_t>(index) < names.size())
                         ? static_cast<std::size_t>(index)
                         : 0U;
    return names[idx];
}

void ReadVideoSettings(const toml::table& table, Settings& out)
{
    out.fullscreen = table["video"]["fullscreen"].value_or(false);
    out.aspect_mode = ParseChoice(table["video"]["aspect"], kAspectNames, 0);
    const std::string filter =
        core::LowerAscii(table["video"]["filter"].value_or(std::string{"nearest"}));
    out.linear_filter = (filter == "bilinear" || filter == "linear");
    out.present_shader = ParseChoice(table["video"]["present_shader"], kPresentShaderNames, 0);
    out.tex_3d_filter = ParseChoice(table["video"]["tex_3d_filter"], kTex3dFilterNames, 0);
    out.dither_mode = ParseChoice(table["video"]["dither"], kDitherNames, 0);
    out.color_24bit = table["video"]["color_24bit"].value_or(false);
    out.post_shader = ParseChoice(table["video"]["post_shader"], kPostShaderNames, 0);
    out.flash_reduction = table["video"]["flash_reduction"].value_or(false);
    out.vsync_mode = ParseChoice(table["video"]["vsync"], kVsyncNames, 0);
    out.show_fps = table["video"]["show_fps"].value_or(false);
    constexpr std::int64_t kMaxMetricsHudMode = 2;
    if (const auto hud_mode = table["video"]["metrics_hud_mode"].value<std::int64_t>())
    {
        out.metrics_hud_mode =
            static_cast<int>(std::clamp<std::int64_t>(*hud_mode, 0, kMaxMetricsHudMode));
    }
    else
    {
        out.metrics_hud_mode = out.show_fps ? 1 : 0;
    }
    out.show_fps = (out.metrics_hud_mode > 0);
    out.debug_vram = table["video"]["debug_vram"].value_or(false);
    constexpr std::int64_t kMaxHudOpacity = 100;
    out.hud_opacity = static_cast<int>(std::clamp<std::int64_t>(
        table["video"]["hud_opacity"].value_or(kDefaultHudOpacity), 0, kMaxHudOpacity));
    out.hud_corner = ParseChoice(table["video"]["hud_corner"], kHudCornerNames, 0);
    out.ui_backend = ParseChoice(table["video"]["ui_backend"], kUiBackendNames, 0);
}

void ReadAudioAndGameplaySettings(const toml::table& table, Settings& out)
{
    out.volume = std::clamp(static_cast<float>(table["audio"]["volume"].value_or(1.0)), 0.0F, 1.0F);
    out.music_volume =
        std::clamp(static_cast<float>(table["audio"]["music_volume"].value_or(1.0)), 0.0F, 1.0F);
    out.sfx_volume =
        std::clamp(static_cast<float>(table["audio"]["sfx_volume"].value_or(1.0)), 0.0F, 1.0F);
    out.audio_latency_mode = ParseChoice(table["audio"]["latency"], kAudioLatencyNames, 1);
    out.muted = table["audio"]["muted"].value_or(false);
    out.mute_output = table["audio"]["mute_output"].value_or(false);
    out.mute_on_focus_loss = table["audio"]["mute_on_focus_loss"].value_or(true);
    out.pause_on_focus_loss = table["audio"]["pause_on_focus_loss"].value_or(false);

    if (const auto raw_ff = table["gameplay"]["fast_forward_speed"].value<std::int64_t>())
    {
        out.fast_forward_speed = NormalizeFastForwardSpeed(*raw_ff);
    }
    else
    {
        out.fast_forward_speed = kDefaultFastForwardSpeed;
    }
    const std::string ff_mode =
        core::LowerAscii(table["gameplay"]["fast_forward_mode"].value_or(std::string{"hold"}));
    out.fast_forward_toggle = (ff_mode == "toggle");
    out.mute_fast_forward = table["gameplay"]["mute_fast_forward"].value_or(false);
    out.rewind_enabled = table["gameplay"]["rewind_enabled"].value_or(true);
    out.glyph_style = ParseChoice(table["gameplay"]["glyph_style"], kGlyphStyleNames, 0);
    out.turbo_confirm = table["gameplay"]["turbo_confirm"].value_or(false);
    out.input_display = table["gameplay"]["input_display"].value_or(false);
    out.suspend_on_quit = table["gameplay"]["suspend_on_quit"].value_or(false);
    out.fast_cd_load = table["gameplay"]["fast_cd_load"].value_or(false);
    out.intro_fade = table["gameplay"]["intro_fade"].value_or(true);

    out.cheats.no_random_encounters = table["cheats"]["no_random_encounters"].value_or(false);
    out.cheats.exp_multiplier = ClampCheatMultiplier(
        static_cast<int>(table["cheats"]["exp_multiplier"].value_or<std::int64_t>(1)));
    out.cheats.zenny_multiplier = ClampCheatMultiplier(
        static_cast<int>(table["cheats"]["zenny_multiplier"].value_or<std::int64_t>(1)));
    out.cheats.drop_rate_multiplier = ClampCheatMultiplier(
        static_cast<int>(table["cheats"]["drop_rate_multiplier"].value_or<std::int64_t>(1)));
}

toml::table& SubTable(toml::table& table, std::string_view name)
{
    if (!table[name].is_table())
    {
        table.insert_or_assign(name, toml::table{});
    }
    return *table[name].as_table();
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
    {"--disc PATH", "Play", "The same, as a switch"},
    {"--doctor", "Play", "Print a plain-English environment and disc diagnostic report, then exit"},
    {"save export|import MCR FILE [--slot N] [--format toml|json]", "Play",
     "Export or import a memory card save slot as human-readable TOML or JSON"},
    {"-h, --help", "Play", "Show this help"},
    {"--help-all", "Play", "Show this help with the Developer options"},
    {"--config FILE", "Settings",
     "Read this settings file (default: <name>.toml in your user folder)"},
    {"--log-level LEVEL", "Settings",
     "Log error, warn, info or debug and above (default: info; [log] level in the file)"},
    {"-v, --verbose", "Settings", "Log one level more; -q, --quiet logs one level less"},
    {"--log-file FILE", "Settings",
     "Write the log here (default: <name>.log in your user folder; the last run is kept as "
     "<name>.previous.log)"},
    {"--internal-res N", "Settings",
     "Draw at N times the PS1 resolution (default: 1; 0 picks for the window)"},
    {"--mute-audio", "Settings",
     "Mute system audio output while still running the SPU mixer and --audio-out "
     "([audio] mute_output)"},
    {"--fast-cd-load", "Settings",
     "Accelerate non-streaming CD loads within the game's sector buffer limit "
     "([gameplay] fast_cd_load)"},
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
    {"--hud-mode N", "Developer",
     "Override metrics HUD layout (0=Off, 1=Horizontal, 2=Compact, 3=Graph, 4=Full)"},
    {"--ui-backend NAME", "Developer", "Overlay draw backend: imgui (default) or native"},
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
        text += "\n" + std::string(group) + ":\n";
        for (const HelpLine& line : kHelp)
        {
            if (std::string_view(line.group) == group)
            {
                text += std::format("  {}\n      {}\n", line.usage,
                                    FormatHelpLine(line.text, game.config_name));
            }
        }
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
    const auto raw_res = table["video"]["internal_res"].value<std::int64_t>();
    const unsigned res = raw_res.has_value()
                             ? std::min(static_cast<unsigned>(std::max<std::int64_t>(0, *raw_res)),
                                        kMaxInternalResSetting)
                             : 1U;
    Settings out{
        .disc = table["disc"]["path"].value_or(std::string{}),
        .internal_res = res,
        .window_width = PositiveSetting(table["window"]["width"]),
        .window_height = PositiveSetting(table["window"]["height"]),
        .log_level = table["log"]["level"].value_or(std::string{}),
    };
    ReadVideoSettings(table, out);
    ReadAudioAndGameplaySettings(table, out);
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

namespace
{
void WriteVideoAndAudioTable(toml::table& table, const Settings& settings)
{
    toml::table& video = SubTable(table, "video");
    video.insert_or_assign("internal_res", static_cast<std::int64_t>(std::min(
                                               settings.internal_res, kMaxInternalResSetting)));
    video.insert_or_assign("fullscreen", settings.fullscreen);
    video.insert_or_assign("aspect", NameOrFirst(kAspectNames, settings.aspect_mode));
    video.insert_or_assign("filter", settings.linear_filter ? "bilinear" : "nearest");
    video.insert_or_assign("present_shader",
                           NameOrFirst(kPresentShaderNames, settings.present_shader));
    video.insert_or_assign("tex_3d_filter", NameOrFirst(kTex3dFilterNames, settings.tex_3d_filter));
    video.insert_or_assign("dither", NameOrFirst(kDitherNames, settings.dither_mode));
    video.insert_or_assign("color_24bit", settings.color_24bit);
    video.insert_or_assign("post_shader", NameOrFirst(kPostShaderNames, settings.post_shader));
    video.insert_or_assign("flash_reduction", settings.flash_reduction);
    video.insert_or_assign("vsync", NameOrFirst(kVsyncNames, settings.vsync_mode));
    constexpr int kMaxHudMode = 2;
    const int hud_mode = (settings.metrics_hud_mode == 0 && settings.show_fps)
                             ? 1
                             : std::clamp(settings.metrics_hud_mode, 0, kMaxHudMode);
    video.insert_or_assign("metrics_hud_mode", static_cast<std::int64_t>(hud_mode));
    video.insert_or_assign("show_fps", hud_mode > 0);
    video.insert_or_assign("debug_vram", settings.debug_vram);
    constexpr int kMaxHudOpacity = 100;
    video.insert_or_assign("hud_opacity", static_cast<std::int64_t>(
                                              std::clamp(settings.hud_opacity, 0, kMaxHudOpacity)));
    video.insert_or_assign("hud_corner", NameOrFirst(kHudCornerNames, settings.hud_corner));
    video.insert_or_assign("ui_backend", NameOrFirst(kUiBackendNames, settings.ui_backend));

    toml::table& audio = SubTable(table, "audio");
    audio.insert_or_assign("volume", static_cast<double>(std::clamp(settings.volume, 0.0F, 1.0F)));
    audio.insert_or_assign("music_volume",
                           static_cast<double>(std::clamp(settings.music_volume, 0.0F, 1.0F)));
    audio.insert_or_assign("sfx_volume",
                           static_cast<double>(std::clamp(settings.sfx_volume, 0.0F, 1.0F)));
    audio.insert_or_assign("latency", NameOrFirst(kAudioLatencyNames, settings.audio_latency_mode));
    audio.insert_or_assign("muted", settings.muted);
    audio.insert_or_assign("mute_output", settings.mute_output);
    audio.insert_or_assign("mute_on_focus_loss", settings.mute_on_focus_loss);
    audio.insert_or_assign("pause_on_focus_loss", settings.pause_on_focus_loss);
}

void WriteGameplayTable(toml::table& table, const Settings& settings)
{
    toml::table& gameplay = SubTable(table, "gameplay");
    gameplay.insert_or_assign("fast_forward_speed",
                              static_cast<std::int64_t>(NormalizeFastForwardSpeed(
                                  static_cast<std::int64_t>(settings.fast_forward_speed))));
    gameplay.insert_or_assign("fast_forward_mode",
                              settings.fast_forward_toggle ? "toggle" : "hold");
    gameplay.insert_or_assign("mute_fast_forward", settings.mute_fast_forward);
    gameplay.insert_or_assign("rewind_enabled", settings.rewind_enabled);
    gameplay.insert_or_assign("glyph_style", NameOrFirst(kGlyphStyleNames, settings.glyph_style));
    gameplay.insert_or_assign("turbo_confirm", settings.turbo_confirm);
    gameplay.insert_or_assign("input_display", settings.input_display);
    gameplay.insert_or_assign("suspend_on_quit", settings.suspend_on_quit);
    gameplay.insert_or_assign("fast_cd_load", settings.fast_cd_load);
    gameplay.insert_or_assign("intro_fade", settings.intro_fade);

    toml::table& cheats = SubTable(table, "cheats");
    cheats.insert_or_assign("no_random_encounters", settings.cheats.no_random_encounters);
    cheats.insert_or_assign("exp_multiplier", static_cast<std::int64_t>(ClampCheatMultiplier(
                                                  settings.cheats.exp_multiplier)));
    cheats.insert_or_assign("zenny_multiplier", static_cast<std::int64_t>(ClampCheatMultiplier(
                                                    settings.cheats.zenny_multiplier)));
    cheats.insert_or_assign("drop_rate_multiplier", static_cast<std::int64_t>(ClampCheatMultiplier(
                                                        settings.cheats.drop_rate_multiplier)));
}
} // namespace

bool SaveSettings(const std::filesystem::path& file, const Settings& settings)
{
    return UpdateSettingsFile(file,
                              [&](toml::table& table)
                              {
                                  WriteVideoAndAudioTable(table, settings);
                                  WriteGameplayTable(table, settings);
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
