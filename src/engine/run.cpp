#include "psx/backend.h"
#include "psx/disc_source.h"
#include "psx/kernel.h"
#include "psx/memcard.h"
#include "psx/psyq_ext.h"

#include "audio_out.h"
#include "core/fs.h"
#include "core/log.h"
#include "diff_capture.h"
#include "engine/disc_prompt.h"
#include "engine/game.h"
#include "engine/images.h"
#include "engine/keybindings.h"
#include "engine/options.h"
#include "engine/overlay.h"
#include "engine/overlay_registry.h"
#include "input_state.h"
#include "machine.h"
#include "observe.h"
#include "spu_log.h"
#include "window_state.h"
#include <SDL3/SDL_log.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <memory>
#include <optional>
#include <ratio>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace engine
{
namespace
{
constexpr int kUsageExitCode = 2;
constexpr std::string_view kPsyzMarkers = "DIWE";

core::Log::Level SdlLevelOf(SDL_LogPriority priority)
{
    switch (priority)
    {
    case SDL_LOG_PRIORITY_CRITICAL:
    case SDL_LOG_PRIORITY_ERROR:
        return core::Log::Level::Error;
    case SDL_LOG_PRIORITY_WARN:
        return core::Log::Level::Warn;
    case SDL_LOG_PRIORITY_INFO:
        return core::Log::Level::Info;
    default:
        return core::Log::Level::Debug;
    }
}

std::string_view SdlCategoryOf(int category)
{
    switch (category)
    {
    case SDL_LOG_CATEGORY_AUDIO:
        return "audio";
    case SDL_LOG_CATEGORY_VIDEO:
    case SDL_LOG_CATEGORY_RENDER:
    case SDL_LOG_CATEGORY_GPU:
        return "video";
    case SDL_LOG_CATEGORY_INPUT:
        return "input";
    case SDL_LOG_CATEGORY_APPLICATION:
        return "psyz";
    default:
        return "sdl";
    }
}

core::Log::Level SdlPsyzLevel(std::string_view& message, core::Log::Level fallback)
{
    constexpr std::size_t kTagSize = 3;
    if (message.size() <= kTagSize || message[0] != '[' || message[2] != ']' ||
        message[kTagSize] != '[')
    {
        return fallback;
    }
    const auto marker = kPsyzMarkers.find(message[1]);
    const auto end = message.find("] ", kTagSize);
    if (marker == std::string_view::npos || end == std::string_view::npos)
    {
        return fallback;
    }
    message.remove_prefix(end + 2);
    constexpr core::Log::Level kLevels[] = {core::Log::Level::Debug, core::Log::Level::Info,
                                            core::Log::Level::Warn, core::Log::Level::Error};
    return kLevels[marker];
}

void ForwardSdlLog([[maybe_unused]] void* user, int category, SDL_LogPriority priority,
                   const char* message)
{
    std::string_view text = message;
    core::Log::Level level = SdlLevelOf(priority);
    if (category == SDL_LOG_CATEGORY_APPLICATION)
    {
        level = SdlPsyzLevel(text, level);
    }
    core::Log::Write(level, SdlCategoryOf(category), text);
}

void InstallSdlLog()
{
    SDL_SetLogOutputFunction(ForwardSdlLog, nullptr);
}

std::optional<InputScript> ReadInputScript(const std::filesystem::path& path)
{
    const auto bytes = core::ReadFileBytes(path);
    if (!bytes)
    {
        return std::nullopt;
    }
    const std::string_view text(reinterpret_cast<const char*>(bytes->data()), bytes->size());
    InputScript script;
    std::string bad_word;
    if (!ParseInputScript(text, script, bad_word))
    {
        core::Log::Error("input", R"("{}" holds "{}" where MASK@FROM-UNTIL was expected)",
                         path.string(), bad_word);
        return std::nullopt;
    }
    return script;
}

struct Session
{
    const Game* game = nullptr;
    Options options;
    Settings settings;
    std::filesystem::path settings_file;
    std::filesystem::path save_dir;
    std::uint32_t soak_state = 0;
    std::uint16_t soak_buttons = 0;
    int soak_hold = 0;
    InputScript script;
    long frame = 0;
    long vsyncs = 0;
};

Session* s_session = nullptr;

void Shutdown(int status, const char* why)
{
    CloseOverlay();
    psx::ShutdownKernel();
    CloseInputState();
    FlushWindowState();
    CloseAudioOut();
    CloseSpuLog();
    psx::ShutdownPlatform();
    psx::ReportStubs();
    ObserveWriteReport(status, why);
    core::Log::Close();
    std::fflush(nullptr);
}

[[noreturn]] void DumpVram()
{
    constexpr std::size_t kBytesPerPixel = 3;
    int width = 0;
    int height = 0;
    unsigned char* rgb = psx::AllocVramDump(width, height);
    const char* path = s_session->options.dump_path.c_str();
    std::FILE* out = rgb != nullptr ? std::fopen(path, "wb") : nullptr;
    if (out != nullptr)
    {
        const auto pixels = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
        std::fprintf(out, "P6\n%d %d\n255\n", width, height);
        std::fwrite(rgb, kBytesPerPixel, pixels, out);
        std::fclose(out);
        core::Log::Info("video", "wrote the {}x{} px VRAM image to \"{}\"", width, height, path);
    }
    else
    {
        core::Log::Error("video", "cannot write the VRAM image to \"{}\"", path);
    }

    std::free(rgb);
    Shutdown(0, "--dump-vram");
    std::_Exit(out != nullptr ? 0 : 1);
}

Pads SoakInput(Session& app)
{
    constexpr std::uint16_t kSelect = 0x0001U;
    constexpr std::uint16_t kStart = 0x0008U;
    constexpr std::uint32_t kHoldMask = 0x0FU;
    constexpr unsigned kXorshiftA = 13U;
    constexpr unsigned kXorshiftB = 17U;
    constexpr unsigned kXorshiftC = 5U;
    constexpr unsigned kUpperWordShift = 16U;

    if (app.soak_hold-- <= 0)
    {
        std::uint32_t& x = app.soak_state;
        x ^= x << kXorshiftA;
        x ^= x >> kXorshiftB;
        x ^= x << kXorshiftC;
        app.soak_buttons = static_cast<std::uint16_t>(x >> kUpperWordShift);
        if ((app.soak_buttons & (kSelect | kStart)) == (kSelect | kStart))
        {
            app.soak_buttons &= static_cast<std::uint16_t>(~kSelect);
        }
        app.soak_hold = static_cast<int>(x & kHoldMask);
    }
    return {.port1 = app.soak_buttons};
}

Pads ScriptInput(const Session& app)
{
    return {.port1 = SampleInputScript(app.script, app.frame, app.vsyncs)};
}

Pads AfterVBlank(const VBlankStep& step, float frame_ms, float sim_ms, float gpu_ms,
                 float present_ms, float sim_rate)
{
    s_session->vsyncs = static_cast<long>(step.vsync);
    s_session->frame = step.frame;
    PollWindowState();
    const RouterOutput router = PollInputRouter();
    OverlayAfterVBlank(router, step.presented, frame_ms, sim_ms, gpu_ms, present_ms, sim_rate);
    Pads pads{.port1 = router.game_pad};
    AdvanceSpuLog();
    if (step.presented)
    {
        ObserveOnFrame();
        long& frames_left = s_session->options.dump_after;
        if (frames_left > 0)
        {
            --frames_left;
            if (frames_left == 0)
            {
                DumpVram();
            }
        }
    }
    if (s_session->options.soak_seed != 0)
    {
        pads = SoakInput(*s_session);
    }
    else if (!s_session->options.input_script.empty())
    {
        pads = ScriptInput(*s_session);
    }
    return pads;
}

void ReportMissingBodies(const OverlayRegistry& overlays, bool list)
{
    const auto missing = overlays.MissingBodies();
    if (missing.empty())
    {
        return;
    }

    std::size_t total = 0;
    for (const ProgramImage& image : overlays.All())
    {
        total += image.functions.size();
    }
    core::Log::Print(list ? core::Log::Level::Info : core::Log::Level::Debug, "game",
                     "{} of {} game functions have no native body yet; --list-missing names them",
                     missing.size(), total);
    if (list)
    {
        for (const ImageFunction* f : missing)
        {
            core::Log::Info("game", "no native body for \"{}\" at 0x{:08X}", f->name, f->address);
        }
    }
}

std::filesystem::path SettingsIn(const Options& options, const Game& game,
                                 const std::filesystem::path& dir)
{
    if (!options.config.empty())
    {
        return options.config;
    }
    return dir.empty() ? dir : dir / std::format("{}.toml", game.config_name);
}

bool Windowed(const Options& options)
{
    return !options.headless && options.dump_after <= 0 && options.soak_seed == 0 &&
           options.input_script.empty() && !options.load_only && !options.list_missing;
}

void Fatal(const Session& app, std::string_view sentence)
{
    core::Log::Error("game", "{}", sentence);
    if (Windowed(app.options))
    {
        ShowFatal(*app.game, sentence);
    }
}

std::string Verify(psx::DiscSource& disc, const Game& game)
{
    const auto system = disc.ReadFile("SYSTEM.CNF");
    if (!system)
    {
        return WrongDiscSentence(std::nullopt, game, "SYSTEM.CNF is missing");
    }
    const auto found =
        SerialInSystemCnf({reinterpret_cast<const char*>(system->data()), system->size()});
    if (found != game.serial)
    {
        return WrongDiscSentence(found, game,
                                 std::format("SYSTEM.CNF does not boot {}", game.serial));
    }
    if (!disc.Find(game.boot_exe))
    {
        return WrongDiscSentence(found, game, std::format("{} is missing", game.boot_exe));
    }
    return {};
}

std::unique_ptr<psx::DiscSource> OpenChosen(const std::filesystem::path& path, const Game& game,
                                            std::string& problem)
{
    const std::array one = {path};
    auto disc = psx::LocateDisc(one, game.boot_exe);
    if (!disc)
    {
        problem = std::format(
            R"("{}" holds no {} disc. Drop its .cue file, or the folder with SYSTEM.CNF in it.)",
            path.string(), game.title);
        return nullptr;
    }
    problem = Verify(*disc, game);
    return problem.empty() ? std::move(disc) : nullptr;
}

void ConfigureLogging(const Session& app, const std::filesystem::path& settings_dir)
{
    auto level = core::Log::Level::Info;
    for (const std::string& name : {app.settings.log_level, app.options.log_level})
    {
        if (name.empty())
        {
            continue;
        }
        if (const auto parsed = core::Log::ParseLevel(name))
        {
            level = *parsed;
        }
        else
        {
            core::Log::Warn("settings",
                            R"("{}" is not a log level (error, warn, info or debug); using "info")",
                            name);
        }
    }
    core::Log::SetLevel(core::Log::Shift(level, app.options.verbosity));
    std::filesystem::path file = app.options.log_file;
    if (file.empty() && Windowed(app.options) && !settings_dir.empty())
    {
        file = settings_dir / std::format("{}.log", app.game->config_name);
    }
    if (!file.empty())
    {
        core::Log::Open(file);
    }
}

std::unique_ptr<psx::DiscSource> LocateVerifiedDisc(const Session& app,
                                                    const std::filesystem::path& exe_dir,
                                                    const std::filesystem::path& settings_dir,
                                                    const Game& game, std::string& problem)
{
    std::error_code cwd_error;
    const auto candidates = DiscCandidates(app.options, app.settings, exe_dir,
                                           std::filesystem::current_path(cwd_error));
    auto disc = psx::LocateDisc(candidates, game.boot_exe);
    if (!disc)
    {
        problem = std::format("No {} disc was found.", game.title);
        const auto cfg_path = settings_dir / std::format("{}.toml", game.config_name);
        core::Log::Error(
            "disc",
            R"(no {} disc found; pass its .cue file or extracted folder as "{} DISC", put {} beside the extracted files, or set path under [disc] in "{}" (supported: serial {}))",
            game.title, game.config_name, game.config_name, cfg_path.string(), game.serial);
        return nullptr;
    }
    problem = Verify(*disc, game);
    if (!problem.empty())
    {
        core::Log::Error("disc", R"("{}" is not the supported disc: {})", disc->Describe(),
                         problem);
        return nullptr;
    }
    return disc;
}

std::unique_ptr<psx::DiscSource> OpenDisc(Session& app, const std::filesystem::path& settings_dir)
{
    std::error_code ec;
    const Game& game = *app.game;
    const std::filesystem::path exe_dir = ExecutableDir();
    const std::filesystem::path settings_path = SettingsIn(app.options, game, settings_dir);
    app.settings = ReadSettings(settings_path);
    ConfigureLogging(app, settings_dir);
    const std::filesystem::path preferred_dir = exe_dir.empty() ? settings_dir : exe_dir;
    app.settings_file = std::filesystem::exists(settings_path, ec)
                            ? settings_path
                            : SettingsIn(app.options, game, preferred_dir);

    std::string problem;
    auto disc = LocateVerifiedDisc(app, exe_dir, settings_dir, game, problem);
    std::optional<std::filesystem::path> picked;
    if (!disc && Windowed(app.options))
    {
        AskForDisc(
            game, problem,
            [&](const std::filesystem::path& path)
            {
                std::string why;
                disc = OpenChosen(path, game, why);
                if (disc)
                {
                    picked = path;
                }
                return why;
            },
            app.settings_file, &app.settings);
    }
    if (!disc)
    {
        return nullptr;
    }
    if (picked && SaveDiscSetting(app.settings_file, *picked))
    {
        core::Log::Info("settings", R"(remembered the disc "{}" in "{}")", picked->string(),
                        app.settings_file.string());
    }
    core::Log::Info("disc", "{} (serial {})", disc->Describe(), game.serial);
    return disc;
}

bool PrepareToRun(Session& app, Machine& machine, psx::DiscSource& disc)
{
    if (!ArmDiffCapture(app.options, app.game->overlays, machine.Images()))
    {
        return false;
    }
    if (app.options.internal_res_given)
    {
        app.settings.internal_res = EffectiveInternalRes(app.options, app.settings);
    }
    psx::SetWindowTitle(std::string(app.game->title).c_str());
    if (app.options.headless || app.options.dump_after > 0)
    {
        psx::SetVsyncMode(psx::kVsyncLimitless);
    }
    if (Windowed(app.options))
    {
        InstallWindowState(app.settings_file, app.settings.window_width,
                           app.settings.window_height);
        InstallInputState(app.settings_file);
        psx::InitAudio();
        InstallOverlay(OverlayConfig{
            .game = app.game,
            .machine = &machine,
            .disc = &disc,
            .settings = &app.settings,
            .settings_file = app.settings_file,
            .save_dir = app.save_dir,
        });
    }
    if (!app.options.audio_out.empty() && !OpenAudioOut(app.options.audio_out))
    {
        return false;
    }
    if (!app.options.spu_log.empty() && !OpenSpuLog(app.options.spu_log))
    {
        return false;
    }
    psx::SetInternalResolution(EffectiveInternalRes(app.options, app.settings));
    return true;
}

bool LoadInputScript(Session& app)
{
    if (app.options.input_script.empty())
    {
        return true;
    }
    auto script = ReadInputScript(app.options.input_script);
    if (!script)
    {
        core::Log::Error("input", R"(cannot read the input script "{}")",
                         app.options.input_script.string());
        return false;
    }
    app.script = std::move(*script);
    return true;
}

VBlankStep StepBatch(Machine& machine, const Pads& pads, unsigned substeps)
{
    VBlankStep step{};
    bool any_presented = false;
    for (unsigned s = 0; s < substeps; ++s)
    {
        step = machine.StepVBlank(pads, (s + 1U) == substeps);
        any_presented = any_presented || step.presented;
        if (!step.running)
        {
            break;
        }
    }
    step.presented = any_presented;
    return step;
}

void RunGame(Machine& machine, std::chrono::steady_clock::time_point started)
{
    constexpr float kMsPerSec = 1000.0F;
    Pads pads;
    bool first_frame = true;
    auto prev_frame_tp = std::chrono::steady_clock::now();
    while (!psx::QuitRequested())
    {
        if (OverlayIsPaused())
        {
            StepOverlayPaused();
            prev_frame_tp = std::chrono::steady_clock::now();
            continue;
        }
        const unsigned substeps = OverlayFastForwardSteps();
        const auto sim_start = std::chrono::steady_clock::now();
        const VBlankStep step = StepBatch(machine, pads, substeps);
        if (!step.running)
        {
            break;
        }
        const auto after_tp = std::chrono::steady_clock::now();
        const auto total_ms = static_cast<float>(
            std::chrono::duration<double, std::milli>(after_tp - prev_frame_tp).count());
        const auto step_ms = static_cast<float>(
            std::chrono::duration<double, std::milli>(after_tp - sim_start).count());
        prev_frame_tp = after_tp;
        const auto gpu_ms = static_cast<float>(psx::GetVideoStats().draw_time_ms);
        const float present_ms = std::max(0.0F, total_ms - gpu_ms);
        const float sim_ms = std::max(0.0F, step_ms - present_ms);
        const float sim_rate =
            total_ms > 0.0F ? (static_cast<float>(substeps) * kMsPerSec / total_ms) : 0.0F;
        pads = AfterVBlank(step, total_ms, sim_ms, gpu_ms, present_ms, sim_rate);
        if (first_frame && step.presented)
        {
            first_frame = false;
            const auto elapsed = std::chrono::steady_clock::now() - started;
            core::Log::Info("game", "ready in {} ms",
                            std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count());
        }
    }
}

int RunSession(Session& app, std::chrono::steady_clock::time_point started)
{
    const auto settings_dir = SettingsDir(app.game->config_name);
    app.save_dir = psx::ResolveSaveDir(settings_dir, !Windowed(app.options));
    psx::ConfigureMemCards(app.save_dir);
    const auto disc = OpenDisc(app, settings_dir);
    if (!disc)
    {
        return kUsageExitCode;
    }
    const auto machine = Machine::Boot(*disc, *app.game, Shutdown);
    if (!machine)
    {
        Fatal(app,
              std::format("The game could not start. Start {} again; if it keeps failing, check "
                          "that the disc is intact.",
                          app.game->config_name));
        return 1;
    }
    ReportMissingBodies(machine->Images(), app.options.list_missing);
    if (app.options.load_only || app.options.list_missing)
    {
        return 0;
    }
    if (!PrepareToRun(app, *machine, *disc))
    {
        Fatal(app,
              std::format("The game could not set up its window or sound. Close other programs "
                          "that use them and start {} again.",
                          app.game->config_name));
        return 1;
    }
    RunGame(*machine, started);
    Shutdown(0, "the game returned");
    return 0;
}

}

int Run(int argc, char** argv, const Game& game)
{
    const auto started = std::chrono::steady_clock::now();
    static Session s_app{};
    s_app.game = &game;
    s_app.options = ParseOptions(argc, argv);
    if (s_app.options.help || s_app.options.help_all)
    {
        std::fputs(HelpText(s_app.options.help_all, game).c_str(), stdout);
        return 0;
    }
    s_app.soak_state = static_cast<std::uint32_t>(s_app.options.soak_seed);
    s_session = &s_app;
    if (!LoadInputScript(s_app))
    {
        return kUsageExitCode;
    }
    InstallSdlLog();
    ObserveStart(s_app.options, game.overlays);
    return RunSession(s_app, started);
}

}
