#include "app/options.h"

#include "base/fs.h"
#include "base/log.h"

#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#define TOML_EXCEPTIONS 0
#include <toml++/toml.hpp>

namespace bof3
{
namespace
{
constexpr std::string_view kUntilImage = "image:";
constexpr int kDecimalBase = 10;

std::vector<long> ParseFrames(std::string_view list)
{
    std::vector<long> frames;
    while (!list.empty())
    {
        long frame = 0;
        const auto [end, error] = std::from_chars(list.data(), list.data() + list.size(), frame);
        if (error != std::errc{})
        {
            break;
        }
        frames.push_back(frame);
        list.remove_prefix(static_cast<std::size_t>(end - list.data()));
        if (!list.empty())
        {
            list.remove_prefix(1);
        }
    }
    return frames;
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

constexpr std::array<OptionSpec, 28> kOptionSpecs = {{
    {"--help", 0, SetFlag<&Options::help>},
    {"-h", 0, SetFlag<&Options::help>},
    {"--help-all", 0, SetFlag<&Options::help_all>},
    {"--headless", 0, SetFlag<&Options::headless>},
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
    {"--log-level", 1, [](Options& o, std::span<const char* const> a) { o.log_level = a[0]; }},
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
    {"--shot", 1, [](Options& o, std::span<const char* const> a) { o.shots = ParseFrames(a[0]); }},
    {"--diff", 1,
     [](Options& o, std::span<const char* const> a)
     {
         const std::string_view spec = a[0];
         const auto colon = spec.find(':');
         o.diff_function = spec.substr(0, colon);
         if (colon != std::string_view::npos)
         {
             o.diff_nth =
                 static_cast<unsigned>(std::strtoul(a[0] + colon + 1, nullptr, kDecimalBase));
         }
     }},
    {"--dump-vram", 2,
     [](Options& o, std::span<const char* const> a)
     {
         o.dump_after = std::strtol(a[0], nullptr, kDecimalBase);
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
    if ((options.dump_after > 0 || options.headless) && !options.internal_res_given)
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
            Log::Warn("settings",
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
    if (!WriteFileAtomic(file, bytes, &error))
    {
        Log::Warn("settings", "cannot write \"{}\": {}; the setting is not saved", file.string(),
                  error);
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
    {"-h, --help", "Play", "Show this help"},
    {"--help-all", "Play", "Show this help with the Developer options"},
    {"--config FILE", "Settings",
     "Read this settings file (default: bof3.toml in your user folder)"},
    {"--log-level LEVEL", "Settings",
     "Log error, warn, info or debug and above (default: info; [log] level in the file)"},
    {"-v, --verbose", "Settings", "Log one level more; -q, --quiet logs one level less"},
    {"--log-file FILE", "Settings",
     "Write the log here (default: bof3.log in your user folder; the last run is kept as "
     "bof3.previous.log)"},
    {"--internal-res N", "Settings",
     "Draw at N times the PS1 resolution (default: 1; 0 picks for the window)"},
    {"--headless", "Developer", "Run without a window or sound, at 1x (default: off)"},
    {"--frames N", "Developer", "Stop after N frames (default: run until closed)"},
    {"--until image:NAME", "Developer", "Stop when that program image loads"},
    {"--seed SEED", "Developer", "Press random buttons from this seed (--soak is the same)"},
    {"--input FILE", "Developer", "Press the buttons FILE schedules (MASK@FROM-UNTIL words)"},
    {"--shot F[,F...]", "Developer", "Save a screenshot at these frames"},
    {"--vram-dump", "Developer", "Save the whole VRAM as a PNG at the end"},
    {"--dump-vram N FILE", "Developer", "Write the VRAM after N frames, then exit"},
    {"--out DIR", "Developer", "Folder for screenshots and the report"},
    {"--audio-out FILE", "Developer",
     "Write the game's sound to this WAV, in step with the frames, instead of a sound device"},
    {"--spu-log FILE", "Developer",
     "Write every SPU register write as FRAME OFFSET VALUE lines (hex), for comparing sound"},
    {"--report FILE", "Developer", "Write a JSON summary of the run"},
    {"--diff NAME[:N]", "Developer", "Compare the Nth call of a game function with the PS1 code"},
    {"--list-missing", "Developer", "List game functions with no native code, then exit"},
    {"--load-only", "Developer", "Stop after loading the executable"},
};

}

std::string HelpText(bool all)
{
    std::string text =
        "Usage: bof3 [options] [DISC]\n\nPlay Breath of Fire III (USA) from your own disc.\n";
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
                text += std::string("  ") + line.usage + "\n      " + line.text + "\n";
            }
        }
    }
    text += "\nExamples:\n  bof3 \"Breath of Fire III (USA).cue\"\n  bof3 ~/games/bof3-files\n";
    return text;
}

Options ParseOptions(int argc, char** argv)
{
    Options options;
    for (int i = 1; i < argc; ++i)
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
        Log::Warn("settings", "cannot read \"{}\": {}; using the defaults", file.string(), reason);
        return {};
    }
    const toml::table& table = parsed.table();
    return Settings{
        .disc = table["disc"]["path"].value_or(std::string{}),
        .internal_res = PositiveSetting(table["video"]["internal_res"]),
        .window_width = PositiveSetting(table["window"]["width"]),
        .window_height = PositiveSetting(table["window"]["height"]),
        .log_level = table["log"]["level"].value_or(std::string{}),
    };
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

unsigned EffectiveInternalRes(const Options& options, const Settings& settings)
{
    if (options.internal_res_given)
    {
        return options.internal_res;
    }

    return options.dump_after > 0 || options.headless ? 1U : settings.internal_res;
}

std::vector<std::filesystem::path> DiscCandidates(const Options& options, const Settings& settings,
                                                  const std::filesystem::path& exe_dir,
                                                  const std::filesystem::path& current_dir)
{
    return {options.disc, exe_dir, current_dir, settings.disc};
}

}
