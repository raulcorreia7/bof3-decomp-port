// What the player asked for: the command line and the settings file (bof3.toml). Where the
// settings file lives is the app's business (SDL's per-user folder, or portable mode).
#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace bof3 {

struct Options {
    std::filesystem::path disc;  // `--disc PATH` or a positional .cue (a dropped file)
    std::filesystem::path config;  // `--config PATH`: another settings file than bof3.toml
    bool help = false;  // `--help` or `-h`
    bool help_all = false;  // `--help-all`: the developer options too
    bool load_only = false;  // stop after loading the executable (a smoke test)
    bool list_missing = false;  // print every game function with no native body
    long dump_after = 0;  // write VRAM to dump_path after this many frames, then exit
    std::string dump_path;
    unsigned internal_res = 0;  // `--internal-res N`; 0 is PsyZ's AUTO, a VRAM dump pins 1
    bool internal_res_given = false;  // `--internal-res` was on the command line
    unsigned long soak_seed = 0;  // `--seed SEED` (or --soak): random pad input; 0 is off
    std::filesystem::path input_script;

    // Observing a run without a display (docs/observe.md).
    bool headless = false;  // `--headless`: no window, no sound device, 1x
    long frames = 0;  // `--frames N`: end after N frames; with --until, the timeout
    std::string until_image;  // `--until image:NAME`: end when that program image installs
    std::vector<long> shots;  // `--shot F[,F...]`: a PNG of the display area at those frames
    bool vram_dump = false;  // `--vram-dump`: a PNG of the whole VRAM when the run ends
    std::filesystem::path out_dir;  // `--out DIR`: artifacts; build/observe/run when headless
    std::filesystem::path report;  // `--report FILE`: JSON summary; DIR/report.json by default
    std::string diff_function;  // `--diff NAME[:N]`: capture the Nth call (default 1) of NAME
    unsigned diff_nth = 1;
};

// The text of `--help`; `all` adds the Developer group.
std::string HelpText(bool all);

// The options in `argv`; unknown arguments are ignored.
Options ParseOptions(int argc, char** argv);

struct Settings {
    std::filesystem::path disc;  // [disc] path = "PATH"
    unsigned internal_res = 0;  // [video] internal_res = N (0 is PsyZ's AUTO)
    unsigned window_width = 0;  // [window] width = W (0: a 4:3 size that fits the monitor)
    unsigned window_height = 0;  // [window] height = H
};

// The settings in `file`; a missing file gives the defaults, a malformed one is reported.
Settings ReadSettings(const std::filesystem::path& file);

// Saves `disc` as [disc] path in `file`, keeping everything else in it.
bool SaveDiscSetting(const std::filesystem::path& file, const std::filesystem::path& disc);

// Saves the window size as [window] width and height in `file`, keeping everything else in it.
bool SaveWindowSize(const std::filesystem::path& file, unsigned width, unsigned height);

// The internal resolution: the command line's, 1x for reference runs, else the settings'.
unsigned EffectiveInternalRes(const Options& options, const Settings& settings);

// The disc candidates in search order: the argument, the executable's folder, the current
// folder, the configured path.
std::vector<std::filesystem::path> DiscCandidates(const Options& options, const Settings& settings,
                                                  const std::filesystem::path& exe_dir,
                                                  const std::filesystem::path& current_dir);

}  // namespace bof3
