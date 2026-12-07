#include "core/log.h"
#include "core/options.h"
#include "core/overlay_registry.h"
#include "dev/call_redirect.h"
#include "disc/disc_source.h"
#include "game/images.h"
#include "sdk/cd.h"
#include "sdk/stubs.h"

#include "audio_out.h"
#include "diff_capture.h"
#include "disc_prompt.h"
#include "input_state.h"
#include "machine.h"
#include "observe.h"
#include "program_loader.h"
#include "sdl_log.h"
#include "spu_log.h"
#include "window_state.h"
#include <psyz/audio.h>
#include <psyz/input.h>
#include <psyz/system.h>
#include <psyz/video.h>

#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace {
constexpr std::string_view kSettingsFile = "bof3.toml";
constexpr std::string_view kLogFile = "bof3.log";

void FirstRun(const std::filesystem::path& settings_dir) {
    bof3::Log::Error("disc",
                     "no Breath of Fire III disc found; pass its .cue file or extracted folder as "
                     "\"bof3 DISC\", put bof3 beside the extracted files, or set path under [disc] "
                     "in \"{}\" (supported: serial {})",
                     (settings_dir / kSettingsFile).string(),
                     bof3::generated::kDiscIdentity.serial);
}

struct Press {
    std::uint16_t mask;
    long from;
    long until;
};

std::optional<std::vector<Press>> ReadInputScript(const std::filesystem::path& path) {
    std::FILE* file = std::fopen(path.string().c_str(), "r");
    if (file == nullptr) {
        return std::nullopt;
    }
    std::string text;
    std::array<char, BUFSIZ> chunk{};
    for (std::size_t n = 0; (n = std::fread(chunk.data(), 1, chunk.size(), file)) > 0;) {
        text.append(chunk.data(), n);
    }
    std::fclose(file);
    std::vector<Press> presses;
    std::istringstream lines(text);
    std::string line;
    while (std::getline(lines, line)) {
        line = line.substr(0, line.find('#'));
        std::istringstream words(line);
        std::string word;
        while (words >> word) {
            unsigned mask = 0;
            long from = 0;
            long until = 0;
            if (std::sscanf(word.c_str(), "%x@%ld-%ld", &mask, &from, &until) != 3) {
                bof3::Log::Error("input", R"("{}" holds "{}" where MASK@FROM-UNTIL was expected)",
                                 path.string(), word);
                return std::nullopt;
            }
            presses.push_back({static_cast<std::uint16_t>(mask), from, until});
        }
    }
    return presses;
}

struct App {
    bof3::Options options;
    bof3::Settings settings;
    std::filesystem::path settings_file;
    std::uint32_t soak_state = 0;
    std::uint16_t soak_buttons = 0;
    int soak_hold = 0;
    std::vector<Press> presses;
    long frame = 0;
};

App* g_app;

void Shutdown(int status, const char* why) {
    bof3::FlushWindowState();
    bof3::CloseAudioOut();
    bof3::CloseSpuLog();
    bof3::ReportStubs();
    bof3::observe::WriteReport(status, why);
    bof3::Log::Close();
    std::fflush(nullptr);
}

[[noreturn]] void DumpVram() {
    constexpr std::size_t kBytesPerPixel = 3;
    int width = 0;
    int height = 0;
    unsigned char* rgb = Psyz_VideoAllocVramDump(&width, &height);
    const char* path = g_app->options.dump_path.c_str();
    std::FILE* out = rgb ? std::fopen(path, "wb") : nullptr;
    if (out) {
        const auto pixels = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
        std::fprintf(out, "P6\n%d %d\n255\n", width, height);
        std::fwrite(rgb, kBytesPerPixel, pixels, out);
        std::fclose(out);
        bof3::Log::Info("video", "wrote the {}x{} px VRAM image to \"{}\"", width, height, path);
    } else {
        bof3::Log::Error("video", "cannot write the VRAM image to \"{}\"", path);
    }

    std::free(rgb);
    Shutdown(0, "--dump-vram");
    std::_Exit(out ? 0 : 1);
}

bof3::Pads SoakInput(App& app) {
    constexpr std::uint16_t kSelect = 0x0001U;
    constexpr std::uint16_t kStart = 0x0008U;
    constexpr std::uint32_t kHoldMask = 0x0FU;

    if (app.soak_hold-- <= 0) {
        std::uint32_t& x = app.soak_state;
        x ^= x << 13U;
        x ^= x >> 17U;
        x ^= x << 5U;
        app.soak_buttons = static_cast<std::uint16_t>(x >> 16U);
        if ((app.soak_buttons & (kSelect | kStart)) == (kSelect | kStart)) {
            app.soak_buttons &= static_cast<std::uint16_t>(~kSelect);
        }
        app.soak_hold = static_cast<int>(x & kHoldMask);
    }
    return {.port1 = app.soak_buttons};
}

bof3::Pads ScriptInput(const App& app) {
    std::uint16_t buttons = 0;
    for (const Press& press : app.presses) {
        if (app.frame >= press.from && app.frame < press.until) {
            buttons |= press.mask;
        }
    }
    return {.port1 = buttons};
}

bof3::Pads AfterFrame() {
    bof3::PollWindowState();
    bof3::Pads pads{.port1 = bof3::PollInputState()};
    bof3::PumpAudioOut();
    bof3::AdvanceSpuLog();
    bof3::observe::OnFrame();
    if (g_app->options.soak_seed != 0) {
        pads = SoakInput(*g_app);
    } else if (!g_app->options.input_script.empty()) {
        pads = ScriptInput(*g_app);
    }
    ++g_app->frame;

    long& frames_left = g_app->options.dump_after;
    if (frames_left > 0) {
        --frames_left;
        if (frames_left == 0) {
            DumpVram();
        }
    }
    return pads;
}

void ReportMissingBodies(const bof3::OverlayRegistry& overlays, bool list) {
    const auto missing = overlays.MissingBodies();
    if (missing.empty()) {
        return;
    }

    std::size_t total = 0;
    for (const bof3::ProgramImage& image : bof3::generated::kProgramImages) {
        total += image.functions.size();
    }
    bof3::Log::Print(list ? bof3::Log::Level::Info : bof3::Log::Level::Debug, "game",
                     "{} of {} game functions have no native body yet; --list-missing names them",
                     missing.size(), total);
    if (list) {
        for (const bof3::ImageFunction* f : missing) {
            bof3::Log::Info("game", "no native body for \"{}\" at 0x{:08X}", f->name, f->address);
        }
    }
}

std::filesystem::path SettingsIn(const bof3::Options& options, const std::filesystem::path& dir) {
    if (!options.config.empty()) {
        return options.config;
    }
    return dir.empty() ? dir : dir / kSettingsFile;
}

std::unique_ptr<bof3::DiscSource> LocateOrBrowse(const App& app,
                                                 const std::filesystem::path& exe_dir,
                                                 std::optional<std::filesystem::path>& browsed) {
    std::error_code ec;
    const auto candidates =
        bof3::DiscCandidates(app.options, app.settings, exe_dir, std::filesystem::current_path(ec));
    if (auto disc = bof3::LocateDisc(candidates, bof3::generated::kDiscLayout)) {
        return disc;
    }
    const bool interactive = !app.options.load_only && !app.options.list_missing &&
                             !app.options.headless && app.options.dump_after <= 0;
    if (!interactive) {
        return nullptr;
    }
    browsed = bof3::BrowseDiscFolder(exe_dir);
    if (!browsed) {
        return nullptr;
    }
    const std::array picked = {*browsed};
    return bof3::LocateDisc(picked, bof3::generated::kDiscLayout);
}

void ConfigureLogging(const App& app, const std::filesystem::path& settings_dir) {
    auto level = bof3::Log::Level::Info;
    for (const std::string& name : {app.settings.log_level, app.options.log_level}) {
        if (name.empty()) {
            continue;
        }
        if (const auto parsed = bof3::Log::ParseLevel(name)) {
            level = *parsed;
        } else {
            bof3::Log::Warn("settings",
                            R"("{}" is not a log level (error, warn, info or debug); using "info")",
                            name);
        }
    }
    bof3::Log::SetLevel(bof3::Log::Shift(level, app.options.verbosity));
    std::filesystem::path file = app.options.log_file;
    const bool windowed = !app.options.headless && app.options.dump_after <= 0 &&
                          app.options.soak_seed == 0 && app.options.input_script.empty() &&
                          !app.options.load_only && !app.options.list_missing;
    if (file.empty() && windowed && !settings_dir.empty()) {
        file = settings_dir / kLogFile;
    }
    if (!file.empty()) {
        bof3::Log::Open(file);
    }
}

std::unique_ptr<bof3::DiscSource> OpenDisc(App& app, const std::filesystem::path& settings_dir) {
    std::error_code ec;
    const std::filesystem::path exe_dir = bof3::ExecutableDir();
    const std::filesystem::path settings_path = SettingsIn(app.options, settings_dir);
    app.settings = bof3::ReadSettings(settings_path);
    ConfigureLogging(app, settings_dir);
    const std::filesystem::path preferred_dir = exe_dir.empty() ? settings_dir : exe_dir;
    app.settings_file = std::filesystem::exists(settings_path, ec)
                            ? settings_path
                            : SettingsIn(app.options, preferred_dir);
    std::optional<std::filesystem::path> browsed;
    auto disc = LocateOrBrowse(app, exe_dir, browsed);
    if (!disc) {
        if (browsed) {
            bof3::ShowDiscError("No Breath of Fire III disc (.cue or extracted files) found in:\n" +
                                browsed->string());
        }
        FirstRun(settings_dir);
        return nullptr;
    }

    if (const auto wrong = bof3::CheckIdentity(*disc, bof3::generated::kDiscIdentity)) {
        bof3::Log::Error("disc", "\"{}\" is not the supported disc: {}", disc->Describe(), *wrong);
        if (browsed) {
            bof3::ShowDiscError("The selected folder does not hold Breath of Fire III (USA):\n" +
                                *wrong);
        }
        return nullptr;
    }
    if (browsed) {
        if (bof3::SaveDiscSetting(app.settings_file, *browsed)) {
            bof3::Log::Info("settings", "remembered the disc folder in \"{}\"",
                            app.settings_file.string());
        }
    }
    bof3::Log::Info("disc", "{} (serial {})", disc->Describe(),
                    bof3::generated::kDiscIdentity.serial);
    return disc;
}

bool PrepareToRun(App& app, const bof3::Machine& machine) {
    if (!bof3::ArmDiffCapture(app.options, bof3::Machine::Functions(), machine.Images())) {
        return false;
    }
    Psyz_SetTitle("Breath of Fire III");
    if (!app.options.headless && app.options.dump_after <= 0 && app.options.soak_seed == 0 &&
        app.options.input_script.empty()) {
        bof3::InstallWindowState(app.settings_file, app.settings.window_width,
                                 app.settings.window_height);
        bof3::InstallInputState(app.settings_file);

        Psyz_AudioInit();
    }
    if (!app.options.audio_out.empty() && !bof3::OpenAudioOut(app.options.audio_out)) {
        return false;
    }
    if (!app.options.spu_log.empty() && !bof3::OpenSpuLog(app.options.spu_log)) {
        return false;
    }
    Psyz_VideoSetInternalResolution(bof3::EffectiveInternalRes(app.options, app.settings));
    return true;
}

bool LoadInputScript(App& app) {
    if (app.options.input_script.empty()) {
        return true;
    }
    auto presses = ReadInputScript(app.options.input_script);
    if (!presses) {
        bof3::Log::Error("input", R"(cannot read the input script "{}")",
                         app.options.input_script.string());
        return false;
    }
    app.presses = std::move(*presses);
    return true;
}

void RunGame(bof3::Machine& machine, std::chrono::steady_clock::time_point started) {
    bof3::Pads pads;
    bool first_frame = true;
    while (machine.RunFrame(pads).running) {
        pads = AfterFrame();
        if (first_frame) {
            first_frame = false;
            const auto elapsed = std::chrono::steady_clock::now() - started;
            bof3::Log::Info("game", "ready in {} ms",
                            std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count());
        }
    }
}

}

int main(int argc, char** argv) {
    const auto started = std::chrono::steady_clock::now();
    static App app{};
    app.options = bof3::ParseOptions(argc, argv);
    if (app.options.help || app.options.help_all) {
        std::fputs(bof3::HelpText(app.options.help_all).c_str(), stdout);
        return 0;
    }
    app.soak_state = static_cast<std::uint32_t>(app.options.soak_seed);
    g_app = &app;
    if (!LoadInputScript(app)) {
        return 2;
    }
    bof3::InstallSdlLog();
    bof3::observe::Start(app.options, bof3::generated::kProgramImages);

    const auto disc = OpenDisc(app, bof3::SettingsDir());
    if (!disc) {
        return 2;
    }
    const auto machine = bof3::Machine::Boot(*disc, Shutdown);
    if (!machine) {
        return 1;
    }

    ReportMissingBodies(machine->Images(), app.options.list_missing);
    if (app.options.load_only || app.options.list_missing) {
        return 0;
    }
    if (!PrepareToRun(app, *machine)) {
        return 1;
    }

    RunGame(*machine, started);
    Shutdown(0, "the game returned");
    return 0;
}
