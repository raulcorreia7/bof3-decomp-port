#include "core/options.h"

#include "core/log.h"

#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#define TOML_EXCEPTIONS 0
#include <toml++/toml.hpp>

namespace bof3 {
namespace {
constexpr std::string_view kUntilImage = "image:";

std::vector<long> ParseFrames(std::string_view list) {
    std::vector<long> frames;
    while (!list.empty()) {
        long frame = 0;
        const auto [end, error] = std::from_chars(list.data(), list.data() + list.size(), frame);
        if (error != std::errc{}) {
            break;
        }
        frames.push_back(frame);
        list.remove_prefix(static_cast<std::size_t>(end - list.data()));
        if (!list.empty()) {
            list.remove_prefix(1);
        }
    }
    return frames;
}

bool ParseSwitch(std::string_view arg, Options& options) {
    const std::pair<std::string_view, bool Options::*> switches[] = {
        {"--help", &Options::help},
        {"-h", &Options::help},
        {"--help-all", &Options::help_all},
        {"--headless", &Options::headless},
        {"--vram-dump", &Options::vram_dump},
        {"--load-only", &Options::load_only},
        {"--list-missing", &Options::list_missing},
    };
    for (const auto& [name, flag] : switches) {
        if (arg == name) {
            options.*flag = true;
            return true;
        }
    }
    return false;
}

bool ParsePathFlag(std::string_view arg, const char* value, Options& options) {
    const std::pair<std::string_view, std::filesystem::path Options::*> paths[] = {
        {"--disc", &Options::disc},           {"--config", &Options::config},
        {"--log-file", &Options::log_file},   {"--input", &Options::input_script},
        {"--out", &Options::out_dir},         {"--report", &Options::report},
        {"--audio-out", &Options::audio_out}, {"--spu-log", &Options::spu_log},
    };
    for (const auto& [name, path] : paths) {
        if (arg == name) {
            options.*path = value;
            return true;
        }
    }
    return false;
}

bool ParseValueFlag(std::string_view arg, const char* value, Options& options,
                    bool& internal_res_given) {
    if (ParsePathFlag(arg, value, options)) {
        return true;
    }
    if (arg == "--log-level") {
        options.log_level = value;
    } else if (arg == "--internal-res") {
        options.internal_res = static_cast<unsigned>(std::strtoul(value, nullptr, 10));
        internal_res_given = true;
    } else if (arg == "--soak" || arg == "--seed") {
        options.soak_seed = std::strtoul(value, nullptr, 10);
    } else if (arg == "--frames") {
        options.frames = std::strtol(value, nullptr, 10);
    } else if (arg == "--until" && std::string_view(value).starts_with(kUntilImage)) {
        options.until_image = std::string_view(value).substr(kUntilImage.size());
    } else if (arg == "--shot") {
        options.shots = ParseFrames(value);
    } else if (arg == "--diff") {
        const std::string_view spec = value;
        const auto colon = spec.find(':');
        options.diff_function = spec.substr(0, colon);
        if (colon != std::string_view::npos) {
            options.diff_nth = static_cast<unsigned>(std::strtoul(value + colon + 1, nullptr, 10));
        }
    } else {
        return false;
    }
    return true;
}

void ApplyDefaults(Options& options, bool internal_res_given) {
    if ((options.dump_after > 0 || options.headless) && !internal_res_given) {
        options.internal_res = 1;
    }
    if (options.headless && options.out_dir.empty()) {
        options.out_dir = "build/observe/run";
    }
    if (options.report.empty() && !options.out_dir.empty()) {
        options.report = options.out_dir / "report.json";
    }
}

unsigned PositiveSetting(toml::node_view<const toml::node> node) {
    const std::int64_t raw = node.value_or<std::int64_t>(0);
    return raw > 0 ? static_cast<unsigned>(raw) : 0U;
}

toml::table& SubTable(toml::table& table, std::string_view name) {
    if (!table[name].is_table()) {
        table.insert_or_assign(name, toml::table{});
    }
    return *table[name].as_table();
}

template <typename Fn>
bool UpdateSettingsFile(const std::filesystem::path& file, Fn&& mutate) {
    if (file.empty()) {
        return false;
    }
    toml::table table;
    std::error_code ec;
    if (std::filesystem::exists(file, ec)) {
        toml::parse_result parsed = toml::parse_file(file.string());
        if (!parsed) {
            Log::Warn("settings",
                      "\"{}\" is malformed; leaving it untouched, so this change is not saved",
                      file.string());
            return false;
        }
        table = std::move(parsed).table();
    }
    if (file.has_parent_path()) {
        std::filesystem::create_directories(file.parent_path(), ec);
    }
    std::forward<Fn>(mutate)(table);
    std::ofstream out(file);
    if (!out) {
        Log::Warn("settings", "cannot write \"{}\"; the setting is not saved", file.string());
        return false;
    }
    out << table << '\n';
    return static_cast<bool>(out);
}

bool IsDiscArgument(std::string_view arg) {
    std::error_code ec;
    const std::filesystem::path path(arg);
    const std::string extension = path.extension().string();
    return extension == ".cue" || extension == ".bin" || extension == ".iso" ||
           std::filesystem::is_directory(path, ec);
}

struct HelpLine {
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

std::string HelpText(bool all) {
    std::string text =
        "Usage: bof3 [options] [DISC]\n\nPlay Breath of Fire III (USA) from your own disc.\n";
    for (const std::string_view group : {"Play", "Settings", "Developer"}) {
        if (group == "Developer" && !all) {
            continue;
        }
        text += "\n" + std::string(group) + ":\n";
        for (const HelpLine& line : kHelp) {
            if (std::string_view(line.group) == group) {
                text += std::string("  ") + line.usage + "\n      " + line.text + "\n";
            }
        }
    }
    text += "\nExamples:\n  bof3 \"Breath of Fire III (USA).cue\"\n  bof3 ~/games/bof3-files\n";
    return text;
}

Options ParseOptions(int argc, char** argv) {
    Options options;
    bool internal_res_given = false;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (i + 1 < argc && ParseValueFlag(arg, argv[i + 1], options, internal_res_given)) {
            ++i;
        } else if (ParseSwitch(arg, options)) {
            continue;
        } else if (arg == "--verbose" || arg == "-v") {
            ++options.verbosity;
        } else if (arg == "--quiet" || arg == "-q") {
            --options.verbosity;
        } else if (arg == "--dump-vram" && i + 2 < argc) {
            options.dump_after = std::strtol(argv[++i], nullptr, 10);
            options.dump_path = argv[++i];
        } else if (!arg.starts_with("-") && IsDiscArgument(arg)) {
            options.disc = arg;
        }
    }

    ApplyDefaults(options, internal_res_given);
    options.internal_res_given = internal_res_given;
    return options;
}

Settings ReadSettings(const std::filesystem::path& file) {
    std::error_code ec;
    if (file.empty() || !std::filesystem::exists(file, ec)) {
        return {};
    }

    toml::parse_result parsed = toml::parse_file(file.string());
    if (!parsed) {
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

bool SaveDiscSetting(const std::filesystem::path& file, const std::filesystem::path& disc) {
    return !disc.empty() && UpdateSettingsFile(file, [&](toml::table& table) {
        SubTable(table, "disc").insert_or_assign("path", disc.generic_string());
    });
}

bool SaveWindowSize(const std::filesystem::path& file, unsigned width, unsigned height) {
    return width != 0 && height != 0 && UpdateSettingsFile(file, [&](toml::table& table) {
               toml::table& window = SubTable(table, "window");
               window.insert_or_assign("width", static_cast<std::int64_t>(width));
               window.insert_or_assign("height", static_cast<std::int64_t>(height));
           });
}

unsigned EffectiveInternalRes(const Options& options, const Settings& settings) {
    if (options.internal_res_given) {
        return options.internal_res;
    }

    return options.dump_after > 0 || options.headless ? 1U : settings.internal_res;
}

std::vector<std::filesystem::path> DiscCandidates(const Options& options, const Settings& settings,
                                                  const std::filesystem::path& exe_dir,
                                                  const std::filesystem::path& current_dir) {
    return {options.disc, exe_dir, current_dir, settings.disc};
}

}
