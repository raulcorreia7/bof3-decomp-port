// The app: the port's entry. It finds and checks the user's disc, maps the PS1 address
// space, loads the executable, clears its BSS as PsyQ's startup does, then runs the game's
// SYS_Main natively.
#include "core/address_space.h"
#include "core/options.h"
#include "core/overlay_registry.h"
#include "core/psx_exe.h"
#include "dev/call_redirect.h"
#include "disc/disc_source.h"
#include "game/images.h"
#include "os/memory.h"
#include "sdk/cd.h"
#include "sdk/stubs.h"

#include "diff_capture.h"
#include "disc_prompt.h"
#include "input_state.h"
#include "observe.h"
#include "program_loader.h"
#include "window_state.h"
#include <psyz/audio.h>
#include <psyz/input.h>
#include <psyz/system.h>
#include <psyz/video.h>

#include <algorithm>
#include <array>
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

extern "C" {
// The executable's BSS as PsyQ's startup (stup2, static in the decomp) clears it: from the
// first BSS word up to the end marker.
extern std::uint32_t g_SysStartupReturn;
extern std::uint32_t D_80190C60;
void SYS_Main(void);  // the game's main loop; never returns
}

namespace {

constexpr std::string_view kExePath = "SLUS_004.22";
constexpr std::string_view kSettingsFile = "bof3.toml";

// Maps RAM and the scratchpad. False when an address range is taken; the reason is logged.
bool MapAddressSpace() {
    constexpr std::uint32_t kPage = 0x1000U;  // the 1 KB scratchpad's page is mapped whole
    return bof3::os::MapFixed(bof3::kRamBase, bof3::kRamSize, "main RAM") &&
           bof3::os::MapFixed(bof3::kScratchpadBase & ~(kPage - 1), kPage, "the scratchpad");
}

// The first-run message when no candidate holds the disc.
void FirstRun(const std::filesystem::path& settings_dir) {
    std::fprintf(stderr,
                 "bof3: no game disc found.\n"
                 "\n"
                 "Point bof3 at your copy of Breath of Fire III (USA, %s):\n"
                 "  - pass the .cue file or the extracted folder: bof3 \"Game.cue\"\n"
                 "  - drop the .cue file on bof3\n"
                 "  - put bof3 beside the extracted files (SYSTEM.CNF, BIN/)\n"
                 "\n"
                 "To remember it, add these two lines to\n"
                 "  %s\n"
                 "  [disc]\n"
                 "  path = \"/path/to/it\"\n"
                 "\n"
                 "Run 'bof3 --help' for all options.\n",
                 bof3::generated::kDiscIdentity.serial,
                 (settings_dir / kSettingsFile).string().c_str());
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
                std::fprintf(stderr, "bof3: %s: not MASK@FROM-UNTIL: %s\n", path.string().c_str(),
                             word.c_str());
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
    std::uint32_t soak_state = 0;  // xorshift32 state for --soak
    std::uint16_t soak_buttons = 0;  // the buttons held, PS1 pad bit order
    int soak_hold = 0;  // frames left before the next press
    std::vector<Press> presses;
    long frame = 0;
    bof3::OverlayRegistry overlays{bof3::generated::kProgramImages, bof3::os::SetExecutable};
};

App* g_app;

// Runs on every way out of the game: a normal end, --dump-vram, an unserved call, a fault.
void Shutdown(int status, const char* why) {
    bof3::FlushWindowState();
    bof3::ReportStubs();
    bof3::observe::WriteReport(status, why);
    std::fflush(nullptr);
}

// Writes VRAM as a binary PPM to --dump-path and ends the process (--dump-vram).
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
        std::printf("bof3: VRAM %dx%d written to %s\n", width, height, path);
    } else {
        std::fprintf(stderr, "bof3: VRAM dump failed\n");
    }

    std::free(rgb);
    Shutdown(0, "--dump-vram");
    std::_Exit(out ? 0 : 1);
}

void SetPad(std::uint16_t buttons) {
    constexpr char kDigitalPad = 0x41;
    constexpr int kButtonShift = 8;
    constexpr unsigned kByteMask = 0xFFU;
    std::array<char, PSYZ_PAD_BUF_LEN> frame{};
    frame[1] = kDigitalPad;
    frame[2] = static_cast<char>(~buttons & kByteMask);
    frame[3] = static_cast<char>(~(buttons >> kButtonShift) & kByteMask);
    Psyz_PadsSet(0, frame.data(), static_cast<int>(frame.size()));
}

// `--soak`: port 0 is a digital pad holding a random set of buttons for a random 1 to 16 frames,
// in place of the host's input. Select+Start held together (the soft reset) is left out.
void SoakInput(App& app) {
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
    SetPad(app.soak_buttons);
}

void ScriptInput(App& app) {
    std::uint16_t buttons = 0;
    for (const Press& press : app.presses) {
        if (app.frame >= press.from && app.frame < press.until) {
            buttons |= press.mask;
        }
    }
    SetPad(buttons);
}

// Runs at the end of every VSync the game calls, on the game's thread: the CD sectors due.
void OnVSync() {
    bof3::PollWindowState();
    bof3::PollInputState();
    bof3::DeliverCdSectors();
    bof3::observe::OnFrame();
    if (g_app->options.soak_seed != 0) {
        SoakInput(*g_app);
    } else if (!g_app->options.input_script.empty()) {
        ScriptInput(*g_app);
    }
    ++g_app->frame;

    long& frames_left = g_app->options.dump_after;
    if (frames_left <= 0) {
        return;
    }
    --frames_left;
    if (frames_left == 0) {
        DumpVram();
    }
}

// How many game functions still lack a native body, and with `list` their names.
void ReportMissingBodies(const bof3::OverlayRegistry& overlays, bool list) {
    const auto missing = overlays.MissingBodies();
    if (missing.empty()) {
        return;
    }

    std::size_t total = 0;
    for (const bof3::ProgramImage& image : bof3::generated::kProgramImages) {
        total += image.functions.size();
    }
    std::fprintf(stderr, "bof3: %zu of %zu game functions have no native body yet%s\n",
                 missing.size(), total, list ? ":" : " (--list-missing names them)");
    if (list) {
        for (const bof3::ImageFunction* f : missing) {
            std::fprintf(stderr, "  0x%08X %s\n", f->address, f->name);
        }
    }
}

// The settings file path: `--config PATH` when given, else `bof3.toml` under `dir`.
std::filesystem::path SettingsIn(const bof3::Options& options, const std::filesystem::path& dir) {
    if (!options.config.empty()) {
        return options.config;
    }
    return dir.empty() ? dir : dir / kSettingsFile;
}

// Finds the disc in standard locations, or prompts interactively on first launch.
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

// The user's disc, found and checked against the release; null after explaining why not.
std::unique_ptr<bof3::DiscSource> OpenDisc(App& app, const std::filesystem::path& settings_dir) {
    std::error_code ec;
    const std::filesystem::path exe_dir = bof3::ExecutableDir();
    const std::filesystem::path settings_path = SettingsIn(app.options, settings_dir);
    app.settings = bof3::ReadSettings(settings_path);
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
        std::fprintf(stderr, "bof3: %s is not the expected disc: %s\n", disc->Describe().c_str(),
                     wrong->c_str());
        if (browsed) {
            bof3::ShowDiscError("The selected folder does not hold Breath of Fire III (USA):\n" +
                                *wrong);
        }
        return nullptr;
    }
    if (browsed) {
        if (bof3::SaveDiscSetting(app.settings_file, *browsed)) {
            std::printf("bof3: remembered disc folder in %s\n", app.settings_file.string().c_str());
        }
    }
    std::printf("bof3: %s\n", disc->Describe().c_str());
    return disc;
}

// Maps the address space and loads the executable from the disc.
bool LoadExecutable(bof3::DiscSource& disc) {
    const auto file = disc.ReadFile(kExePath);
    bof3::PsxExe exe{};
    if (!file || !MapAddressSpace() || !bof3::LoadPsxExe(*file, exe)) {
        return false;
    }
    std::printf("bof3: %s loaded at 0x%08X (%u bytes), entry 0x%08X\n",
                std::string(kExePath).c_str(), exe.t_addr, exe.t_size, exe.pc0);
    return true;
}

// Installs the executable's thunks, audio, CD layer, diagnostics and VSync hook.
bool PrepareToRun(App& app, bof3::DiscSource& disc) {
    if (!bof3::InstallProgramLoader(app.overlays) || !bof3::AttachDisc(disc)) {
        return false;
    }
    if (!bof3::InstallCallRedirect(app.overlays, Shutdown)) {
        std::fprintf(stderr, "bof3: cannot install the call redirect on this platform\n");
        return false;
    }
    if (!bof3::ArmDiffCapture(app.options, bof3::generated::kProgramImages, app.overlays)) {
        return false;
    }
    Psyz_SetTitle("Breath of Fire III");
    // Reference and observed runs keep PsyZ's window, no sound device and their own pad input.
    if (!app.options.headless && app.options.dump_after <= 0 && app.options.soak_seed == 0 &&
        app.options.input_script.empty()) {
        bof3::InstallWindowState(app.settings_file, app.settings.window_width,
                                 app.settings.window_height);
        bof3::InstallInputState(app.settings_file);
        // PsyZ opens the audio device only when the game first sets an XA or CD-DA mode; the
        // PS1's SPU plays from power-on, so sound effects before that need it open now.
        Psyz_AudioInit();
    }
    Psyz_SetVSyncCb(OnVSync);
    Psyz_VideoSetInternalResolution(bof3::EffectiveInternalRes(app.options, app.settings));
    return true;
}

}  // namespace

int main(int argc, char** argv) {
    static App app{};
    app.options = bof3::ParseOptions(argc, argv);
    if (app.options.help || app.options.help_all) {
        std::fputs(bof3::HelpText(app.options.help_all).c_str(), stdout);
        return 0;
    }
    app.soak_state = static_cast<std::uint32_t>(app.options.soak_seed);
    g_app = &app;
    if (!app.options.input_script.empty()) {
        auto presses = ReadInputScript(app.options.input_script);
        if (!presses) {
            std::fprintf(stderr, "bof3: cannot read the input script %s\n",
                         app.options.input_script.string().c_str());
            return 2;
        }
        app.presses = std::move(*presses);
    }
    bof3::observe::Start(app.options, bof3::generated::kProgramImages);

    const auto disc = OpenDisc(app, bof3::SettingsDir());
    if (!disc) {
        return 2;
    }
    if (!LoadExecutable(*disc)) {
        return 1;
    }

    ReportMissingBodies(app.overlays, app.options.list_missing);
    if (app.options.load_only || app.options.list_missing) {
        return 0;
    }
    if (!PrepareToRun(app, *disc)) {
        return 1;
    }

    std::fill(&g_SysStartupReturn, &D_80190C60, 0U);
    bof3::SeedKernelRam();
    SYS_Main();
    Shutdown(0, "the game returned");
    return 0;
}
