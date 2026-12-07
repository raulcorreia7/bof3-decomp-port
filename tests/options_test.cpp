// The command line, bof3.toml (present, missing, malformed), [input.keys] and search order.
#include "core/keybindings.h"
#include "core/options.h"

#include "check.h"

#include <cstddef>
#include <filesystem>
#include <fstream>
#include <string>
#include <unistd.h>
#include <vector>

namespace bof3::test {

namespace {

namespace fs = std::filesystem;

Options Parse(std::vector<std::string> args) {
    std::vector<char*> argv;
    argv.reserve(args.size());
    for (std::string& arg : args) {
        argv.push_back(arg.data());
    }
    return ParseOptions(static_cast<int>(argv.size()), argv.data());
}

void CheckCommandLine() {
    const Options cue = Parse({"bof3", "/discs/Breath of Fire III (USA).cue"});
    CHECK(cue.disc == "/discs/Breath of Fire III (USA).cue");

    const Options flags = Parse({"bof3", "--disc", "/tree", "--config", "/cfg/bof3.toml",
                                 "--list-missing", "--dump-vram", "90", "out.ppm", "--load-only"});
    CHECK(flags.disc == "/tree" && flags.config == "/cfg/bof3.toml");
    CHECK(flags.list_missing && flags.load_only);
    CHECK(flags.dump_after == 90 && flags.dump_path == "out.ppm");
    CHECK(flags.internal_res == 1 && !flags.internal_res_given);  // a VRAM dump compares at 1x

    const Options scaled = Parse({"bof3", "--internal-res", "4", "--dump-vram", "90", "out.ppm"});
    CHECK(scaled.internal_res == 4 && scaled.internal_res_given);
    CHECK(Parse({"bof3", "--soak", "7"}).soak_seed == 7);

    const Options observed =
        Parse({"bof3", "--headless", "--seed", "3", "--frames", "600", "--until",
               "image:emi/title/game/01", "--shot", "10,20", "--vram-dump"});
    CHECK(observed.headless && observed.soak_seed == 3 && observed.frames == 600);
    CHECK(observed.until_image == "emi/title/game/01" && observed.vram_dump);
    CHECK((observed.shots == std::vector<long>{10, 20}) && observed.internal_res == 1);
    const Options diff = Parse({"bof3", "--diff", "Area_RunSetupRecord:3"});
    CHECK(diff.diff_function == "Area_RunSetupRecord" && diff.diff_nth == 3);
    CHECK(Parse({"bof3", "--diff", "Area_RunSetupRecord"}).diff_nth == 1);
    CHECK(observed.out_dir == "build/observe/run" &&
          observed.report == "build/observe/run/report.json");

    const std::string plain = HelpText(false);
    CHECK(plain.starts_with("Usage: bof3 [options] [DISC]") &&
          plain.find("--headless") == std::string::npos);
    CHECK(HelpText(true).find("--headless") != std::string::npos);
    CHECK(Parse({"bof3", "-h"}).help && Parse({"bof3", "--help-all"}).help_all);
    CHECK(Parse({"bof3", "/tmp"}).disc == "/tmp");

    const Options none = Parse({"bof3", "notes.txt"});
    CHECK(none.disc.empty() && none.config.empty() && !none.load_only && none.dump_after == 0 &&
          none.internal_res == 0 && none.soak_seed == 0);
}

void CheckSettingsFile() {
    const fs::path folder =
        fs::temp_directory_path() / ("bof3-options-" + std::to_string(getpid()));
    fs::create_directories(folder);

    std::ofstream(folder / "good.toml") << "[disc]\npath = \"/games/bof3\"\n"
                                        << "[video]\ninternal_res = 2\n"
                                        << "[window]\nwidth = 960\nheight = 720\n"
                                        << "[input.keys]\ncross = \"J\"\n";
    const Settings good = ReadSettings(folder / "good.toml");
    CHECK(good.disc == "/games/bof3" && good.internal_res == 2);
    CHECK(good.window_width == 960 && good.window_height == 720);
    CHECK(ReadSettings(folder / "absent.toml").disc.empty());
    CHECK(ReadSettings({}).disc.empty());

    std::ofstream(folder / "bad.toml") << "[disc]\npath = \n";
    CHECK(ReadSettings(folder / "bad.toml").disc.empty());

    const fs::path cached = folder / "cached.toml";
    CHECK(SaveDiscSetting(cached, "/discs/bof3"));
    CHECK(ReadSettings(cached).disc == "/discs/bof3");
    CHECK(SaveWindowSize(cached, 800, 600));
    const Settings resized = ReadSettings(cached);
    CHECK(resized.disc == "/discs/bof3" && resized.window_width == 800 &&
          resized.window_height == 600);
    CHECK(SaveDiscSetting(folder / "good.toml", "/discs/updated"));
    const Settings updated = ReadSettings(folder / "good.toml");
    CHECK(updated.disc == "/discs/updated" && updated.internal_res == 2 &&
          updated.window_width == 960 && updated.window_height == 720);
    Keybindings kept;
    std::string error;
    CHECK(LoadKeybindingsFile(folder / "good.toml", kept, error));  // other tables survive a save
    CHECK(kept.keys[static_cast<std::size_t>(PadButton::Cross)] == std::vector<std::string>{"J"});
    fs::remove_all(folder);
}

void CheckSearchOrder() {
    Options options;
    options.disc = "/arg";
    const Settings settings{.disc = "/configured", .internal_res = 3};
    const std::vector<fs::path> want = {"/arg", "/exe", "/cwd", "/configured"};
    CHECK(DiscCandidates(options, settings, "/exe", "/cwd") == want);

    CHECK(EffectiveInternalRes(options, settings) == 3);

    options.dump_after = 60;
    CHECK(EffectiveInternalRes(options, settings) == 1);
    options.internal_res = 4;
    options.internal_res_given = true;
    CHECK(EffectiveInternalRes(options, settings) == 4);
}

void CheckKeybindings() {
    const Keybindings defaults = DefaultKeybindings();
    CHECK(defaults.keys[static_cast<std::size_t>(PadButton::Cross)] ==
          std::vector<std::string>{"X"});
    CHECK(defaults.keys[static_cast<std::size_t>(PadButton::Start)] ==
          std::vector<std::string>{"Return"});

    Keybindings custom;
    std::string error;
    CHECK(ParseKeybindings("[input.keys]\ncross = [\"Space\", \"J\"]\nstart = \"Enter\"\nl3 = []\n",
                           custom, error));
    CHECK(custom.keys[static_cast<std::size_t>(PadButton::Cross)] ==
          (std::vector<std::string>{"Space", "J"}));
    CHECK(custom.keys[static_cast<std::size_t>(PadButton::Start)] ==
          std::vector<std::string>{"Enter"});
    CHECK(custom.keys[static_cast<std::size_t>(PadButton::L3)].empty());
    CHECK(custom.keys[static_cast<std::size_t>(PadButton::Up)] == std::vector<std::string>{"Up"});

    CHECK(ParseKeybindings("[disc]\npath = \"/d\"\n", custom, error));  // no table: defaults
    CHECK(custom.keys == defaults.keys);
    CHECK(!ParseKeybindings("[input.keys]\nturbo = \"T\"\n", custom, error));
    CHECK(!ParseKeybindings("[input.keys]\ncross = 4\n", custom, error));
    CHECK(!ParseKeybindings("[input.keys\n", custom, error));
    CHECK(LoadKeybindingsFile("/nonexistent/bof3.toml", custom, error));
    CHECK(custom.keys == defaults.keys);
}

}  // namespace

void TestOptions() {
    CheckCommandLine();
    CheckSettingsFile();
    CheckSearchOrder();
    CheckKeybindings();
}

}  // namespace bof3::test
