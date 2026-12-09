#include "engine/run.h"

#include "psx/audio.h"
#include "psx/cd.h"
#include "psx/disc.h"
#include "psx/kernel.h"
#include "psx/memcard.h"
#include "psx/pad_bits.h"
#include "psx/psyq_ext.h"
#include "psx/snapshot.h"
#include "psx/vsync.h"

#include "audio_out.h"
#include "core/arena.h"
#include "core/fs.h"
#include "core/log.h"
#include "core/profile.h"
#include "core/raii.h"
#include "engine/build_info.h"
#include "engine/cheats.h"
#include "engine/clock.h"
#include "engine/crash.h"
#include "engine/digest_log.h"
#include "engine/doctor.h"
#include "engine/features.h"
#include "engine/input_sdl.h"
#include "engine/keybindings.h"
#include "engine/metrics.h"
#include "engine/options.h"
#include "engine/overlay.h"
#include "engine/save_cli.h"
#include "engine/saves.h"
#include "engine/settings_table.h"
#include "engine/worker.h"
#include "frontend/host.h"
#include "frontend/video_sdl3.h"
#include "machine/game.h"
#include "machine/images.h"
#include "machine/machine.h"
#include "machine/overlay_registry.h"
#include "observe.h"
#include "spu_log.h"
#include <SDL3/SDL_hints.h>
#include <SDL3/SDL_log.h>
#include <SDL3/SDL_messagebox.h>
#include <SDL3/SDL_timer.h>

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
constexpr unsigned kUncappedAudioDecimation = 4U;
constexpr int kUsageExitCode = 2;
constexpr std::string_view kPsyzMarkers = "DIWE";
constexpr std::uint64_t kPostBootSnapshotVSync = 590U;
constexpr std::uint64_t kPostBootRestoreVSync = 620U;

core::Log::Level SDLLevelOf(SDL_LogPriority priority)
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

std::string_view SDLCategoryOf(int category)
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

core::Log::Level SDLPsyzLevel(std::string_view& message, core::Log::Level fallback)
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

void ForwardSDLLog([[maybe_unused]] void* user, int category, SDL_LogPriority priority,
                   const char* message)
{
    std::string_view text = message;
    core::Log::Level level = SDLLevelOf(priority);
    if (category == SDL_LOG_CATEGORY_APPLICATION)
    {
        level = SDLPsyzLevel(text, level);
    }
    core::Log::Write(level, SDLCategoryOf(category), text);
}

void InstallSDLLog()
{
    SDL_SetLogOutputFunction(ForwardSDLLog, nullptr);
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
        core::Log::Error("input", R"("{}": {})", path.string(), bad_word);
        return std::nullopt;
    }
    return script;
}

class CAsyncCardStore final : public psx::ICardStore
{
public:
    void Configure(std::filesystem::path save_dir, IFileWorker* worker)
    {
        m_disk.SetSaveDir(std::move(save_dir));
        m_worker = worker;
    }

    void SetCardName(int port, std::string_view name) { m_disk.SetCardName(port, name); }

    [[nodiscard]] bool Active() const { return m_disk.Active(); }

    void EnsureReady() override { m_disk.EnsureReady(); }

    [[nodiscard]] psx::CardReadStatus Read(int port, std::vector<std::uint8_t>& out) override
    {
        return m_disk.Read(port, out);
    }

    bool Write(int port, std::span<const std::uint8_t> data) override
    {
        if (!m_disk.Active())
        {
            return true;
        }
        if (m_worker != nullptr)
        {
            const std::filesystem::path target = m_disk.CardPath(port);
            if (!m_worker->EnqueueAtomicWrite(target,
                                              std::vector<std::uint8_t>(data.begin(), data.end())))
            {
                core::Log::Warn("memcard", "failed to enqueue async write for \"{}\"",
                                target.string());
                return false;
            }
            return true;
        }
        return m_disk.Write(port, data);
    }

private:
    psx::CDiskCardStore m_disk;
    IFileWorker* m_worker = nullptr;
};

class CDigestLogFeature final : public IFeature
{
public:
    void SetPath(std::filesystem::path path) { m_path = std::move(path); }

    [[nodiscard]] std::string_view Name() const noexcept override { return "digest_log"; }

    [[nodiscard]] bool VanillaDisabled() const noexcept override { return false; }

    [[nodiscard]] bool IsEnabled() const noexcept override
    {
        return m_logger != nullptr && m_logger->IsOpen();
    }

    void Enable() override
    {
        if (m_path.empty())
        {
            return;
        }
        if (!m_logger)
        {
            m_logger = std::make_unique<DigestLogger>();
        }
        if (!m_logger->IsOpen() && !m_logger->Open(m_path))
        {
            m_logger.reset();
        }
    }

    void Disable() override
    {
        if (m_logger)
        {
            m_logger->Close();
            m_logger.reset();
        }
    }

    [[nodiscard]] std::size_t HeapBytes() const noexcept override
    {
        return m_logger ? sizeof(DigestLogger) : 0U;
    }

    [[nodiscard]] DigestLogger* Logger() noexcept { return m_logger.get(); }

private:
    std::filesystem::path m_path;
    std::unique_ptr<DigestLogger> m_logger;
};

struct Session
{
    AudioOut live_audio;
    const Game* game = nullptr;
    std::unique_ptr<Machine> machine;
    std::int64_t frame = 0;
    std::int64_t vsyncs = 0;
    std::int64_t next_flight_snapshot_frame = 1;
    std::uint64_t load_snapshot_min_vsync = 0U;
    OverlayController overlay;
    SpuLogger spu_log;
    CHudFeature hud;
    CInputDisplayFeature input_display;
    CScreenshotFeature screenshot;
    CWidescreenFeature widescreen;
    CVideoFiltersFeature video_filters;
    CTextureScaleFeature texture_scale;
    CAudioFiltersFeature audio_filters;
    AudioRecorder audio_out;
    CFeatureRegistry features;
    CFastForwardFeature fast_forward;
    CRewindFeature rewind;
    std::filesystem::path executable;
    std::filesystem::path settings_file;
    std::filesystem::path save_dir;
    std::filesystem::path data_dir;
    std::vector<bool> dumped;
    CCheats cheats;
    CFastStoryFeature fast_story;
    CDigestLogFeature digest_log;
    CAsyncCardStore async_card_store;
    InputScript script;
    CCrashBackupFeature crash_backup;
    CBattleFastForwardFeature battle_ff;
    CLogoSkipFeature logo_skip;
    CAutoSaveAreaFeature auto_save_area;
    Settings settings;
    CCrashRecorderFeature flight;
    SessionObserver observer;
    Options options;
    CSDLInput input;
    std::uint32_t soak_state = 0;
    int soak_hold = 0;
    std::uint16_t soak_buttons = 0;
    bool load_snapshot_pending = false;
    bool sim_setup_pending = false;
    bool dump_failed = false;
};

Session* s_session = nullptr;

bool CaptureAndWriteSnapshot(const Machine& machine, const std::filesystem::path& path,
                             std::string* error_out = nullptr)
{
    if (path.empty() || !machine.CanSnapshot())
    {
        return false;
    }
    std::vector<std::uint8_t> bytes;
    if (const psx::SnapshotError err = machine.Snapshot(bytes); err != psx::SnapshotError::Ok)
    {
        if (error_out != nullptr)
        {
            *error_out = std::string(SnapshotErrorString(err));
        }
        return false;
    }
    return WriteSnapshotBytes(path, std::move(bytes), nullptr, error_out);
}

void TryWriteSaveSnapshot(const Session& app, int status)
{
    if (status != 0 || app.options.save_snapshot.empty() || app.machine == nullptr ||
        !app.machine->CanSnapshot())
    {
        return;
    }
    std::string error;
    if (!CaptureAndWriteSnapshot(*app.machine, app.options.save_snapshot, &error))
    {
        core::Log::Warn("snapshot", "cannot write \"{}\": {}", app.options.save_snapshot.string(),
                        error);
    }
}

void Shutdown(int status, const char* why)
{
    if (s_session != nullptr)
    {
        TryWriteSaveSnapshot(*s_session, status);
        if (status == 0)
        {
            s_session->crash_backup.EndSession();
        }
        s_session->logo_skip.BindMachine(nullptr);
        s_session->features.DisableAll();
        s_session->overlay.Close();
    }
    psx::ShutdownKernel();
    if (s_session != nullptr)
    {
        s_session->input.Close();
    }
    psx::SetMemCardStore(nullptr);
    SharedDiskWorker().Shutdown();
    if (s_session != nullptr)
    {
        s_session->live_audio.Close();
        s_session->audio_out.Close();
        s_session->spu_log.Close();
        s_session->digest_log.Disable();
    }
    psx::ShutdownPlatform();
    psx::ReportStubs();
    if (s_session != nullptr)
    {
        s_session->observer.WriteReport(status, why);
    }
    core::Log::Close();
    std::fflush(nullptr);
}

bool DumpVram(const VBlankAnchor& at)
{
    constexpr std::size_t kBytesPerPixel = 3;
    int width = 0;
    int height = 0;
    const core::UniqueMalloc<unsigned char> rgb(psx::AllocVramDump(width, height));
    std::string file = s_session->options.dump_path;
    if (const auto slot = file.find("{}"); slot != std::string::npos)
    {
        std::string label = at.event.empty() ? std::to_string(at.offset)
                                             : std::format("{}+{}", at.event, at.offset);
        std::ranges::replace(label, '/', '_');
        file.replace(slot, 2, label);
    }
    const char* path = file.c_str();
    core::UniqueFile out = rgb ? core::OpenFile(file, "wb") : core::UniqueFile{};
    const bool ok = static_cast<bool>(out);
    if (out)
    {
        const auto pixels = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
        std::fprintf(out.get(), "P6\n%d %d\n255\n", width, height);
        std::fwrite(rgb.get(), kBytesPerPixel, pixels, out.get());
        out.reset();
        core::Log::Info("video", "wrote the {}x{} px VRAM image to \"{}\"", width, height, path);
    }
    else
    {
        core::Log::Error("video", "cannot write the VRAM image to \"{}\"", path);
    }
    return ok;
}

void DumpDueVram(Session& app, std::int64_t vblank)
{
    const std::vector<VBlankAnchor>& dumps = app.options.dump_at;
    app.dumped.resize(dumps.size(), false);
    for (std::size_t i = 0; i < dumps.size(); ++i)
    {
        const std::optional<std::int64_t> base = ObservedEventVBlank(dumps[i].event);
        if (!app.dumped[i] && base && vblank >= *base + dumps[i].offset)
        {
            app.dumped[i] = true;
            app.dump_failed = !DumpVram(dumps[i]) || app.dump_failed;
        }
    }
    if (!dumps.empty() && std::ranges::all_of(app.dumped, [](bool done) { return done; }))
    {
        Shutdown(0, "--dump-vram");
        std::_Exit(app.dump_failed ? 1 : 0);
    }
}

Pads SoakInput(Session& app)
{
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
        if ((app.soak_buttons & (psx::PadBit::kSelect | psx::PadBit::kStart)) ==
            (psx::PadBit::kSelect | psx::PadBit::kStart))
        {
            app.soak_buttons &= static_cast<std::uint16_t>(~psx::PadBit::kSelect);
        }
        app.soak_hold = static_cast<int>(x & kHoldMask);
    }
    return {.port1 = app.soak_buttons};
}

Pads ScriptInput(const Session& app)
{
    const PartyPosFn pos_fn = (app.game != nullptr && app.game->cheats != nullptr)
                                  ? app.game->cheats->read_party_pos
                                  : nullptr;
    return {.port1 = SampleInputScript(app.script, app.vsyncs, &ObservedEventVBlank, pos_fn)};
}

bool Windowed(const Options& options)
{
    if (options.headless || !options.dump_at.empty() || options.load_only || options.list_missing)
    {
        return false;
    }
    if (options.offscreen)
    {
        return true;
    }
    return options.soak_seed == 0 && options.input_script.empty();
}

Pads ResolveScriptOrSoakPads(Session& app, const Pads& fallback)
{
    if (app.options.soak_seed != 0)
    {
        return SoakInput(app);
    }
    if (!app.options.input_script.empty())
    {
        return ScriptInput(app);
    }
    return fallback;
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

void Fatal(const Session& app, std::string_view sentence)
{
    core::Log::Error("game", "{}", sentence);
    if (Windowed(app.options))
    {
        ShowFatal(*app.game, sentence);
    }
}

std::string Verify(psx::IDiscSource& disc, const Game& game)
{
    const auto system = disc.ReadFile("SYSTEM.CNF");
    if (!system)
    {
        return WrongDiscSentence(std::nullopt, game, "SYSTEM.CNF is missing");
    }
    const auto found =
        psx::SerialInSystemCnf({reinterpret_cast<const char*>(system->data()), system->size()});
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

std::unique_ptr<psx::IDiscSource> OpenChosen(const std::filesystem::path& path, const Game& game,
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

void OpenLogSink(const Session& app, const std::filesystem::path& exe_dir,
                 const std::filesystem::path& settings_dir)
{
    if (!app.options.log_file.empty())
    {
        core::Log::Open(app.options.log_file);
        return;
    }
    if (!Windowed(app.options))
    {
        return;
    }
    const std::string log_name = std::format("{}.log", app.game->config_name);
    if (!exe_dir.empty() && core::Log::Open(exe_dir / log_name))
    {
        return;
    }
    if (!settings_dir.empty())
    {
        core::Log::Open(settings_dir / log_name);
    }
}

void ConfigureLogging(const Session& app, const std::filesystem::path& exe_dir,
                      const std::filesystem::path& settings_dir)
{
    auto level = core::Log::Level::Info;
    for (const std::string& name : {app.settings.log_level, app.options.log_level})
    {
        if (name.empty())
        {
            continue;
        }
        if (const auto parsed = core::Log::ParseChannelLevel(name))
        {
            level = *parsed;
        }
        else
        {
            core::Log::Warn(
                "settings",
                R"("{}" is not a log level (off, error, warn, info, debug, trace); using "info")",
                name);
        }
    }
    core::Log::SetLevel(core::Log::Shift(level, app.options.verbosity));
    core::Log::ClearChannelLevels();
    for (const std::string& spec : {app.settings.log_channels, app.options.log_channels})
    {
        std::string err;
        if (!spec.empty() && !core::Log::ApplyChannelSpec(spec, &err))
        {
            core::Log::Warn("settings", R"(invalid log channel filter "{}": {})", spec, err);
        }
    }
    OpenLogSink(app, exe_dir, settings_dir);
}

std::unique_ptr<psx::IDiscSource> LocateVerifiedDisc(const Session& app,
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

bool TryRestoreSuspendState(Session& app, Machine& machine)
{
    if (!Windowed(app.options) || !app.settings.suspend_on_quit)
    {
        return true;
    }
    if (!machine.CanSnapshot())
    {
        return false;
    }
    const std::filesystem::path path = SuspendStatePath(app.data_dir);
    std::error_code ec;
    if (path.empty() || !std::filesystem::exists(path, ec))
    {
        return true;
    }
    std::string err;
    if (const auto bytes = core::ReadFileBytes(path, &err);
        bytes && machine.Restore(*bytes) == psx::SnapshotError::Ok)
    {
        app.live_audio.ArmSmoothRamp();
        core::Log::Info("state", "resumed suspend state from \"{}\"", path.string());
    }
    (void)DeleteSaveSlotFile(path);
    return true;
}

void TrySaveSuspendState(const Session& app, const Machine& machine)
{
    if (!Windowed(app.options) || !app.settings.suspend_on_quit)
    {
        return;
    }
    const std::filesystem::path path = SuspendStatePath(app.data_dir);
    if (CaptureAndWriteSnapshot(machine, path))
    {
        core::Log::Info("state", "saved suspend state to \"{}\"", path.string());
    }
}

Settings VanillaSettings()
{
    Settings settings;
    ApplyVanillaSettings(settings);
    return settings;
}

std::filesystem::path WritableSettingsFile(const Options& options, const Game& game,
                                           const std::filesystem::path& settings_path,
                                           const std::filesystem::path& preferred_dir)
{
    if (options.vanilla)
    {
        return {};
    }
    std::error_code ec;
    return std::filesystem::exists(settings_path, ec)
               ? settings_path
               : ResolveConfigPath(options, preferred_dir, game.config_name);
}

std::unique_ptr<psx::IDiscSource> OpenDisc(Session& app, const std::filesystem::path& settings_dir)
{
    const Game& game = *app.game;
    const std::filesystem::path exe_dir = ExecutableDir();
    const std::filesystem::path settings_path =
        ResolveConfigPath(app.options, settings_dir, game.config_name);
    app.settings = app.options.vanilla ? VanillaSettings() : ReadSettings(settings_path);
    std::string override_err;
    const bool overrides_ok = ApplyCliSettingOverrides(app.options, app.settings, &override_err);
    ConfigureLogging(app, exe_dir, settings_dir);
    if (!overrides_ok)
    {
        core::Log::Warn("settings", "{}", override_err);
    }
    app.settings_file = WritableSettingsFile(app.options, game, settings_path,
                                             settings_dir.empty() ? exe_dir : settings_dir);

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

bool OpenTelemetryOutputs(Session& app)
{
    if (!app.options.audio_out.empty() && !app.audio_out.Open(app.options.audio_out))
    {
        return false;
    }
    if (!app.options.spu_log.empty() && !app.spu_log.Open(app.options.spu_log))
    {
        return false;
    }
    if (!app.options.digest_log.empty())
    {
        app.digest_log.SetPath(app.options.digest_log);
        app.digest_log.Enable();
        if (!app.digest_log.IsEnabled())
        {
            return false;
        }
        app.observer.Start(app.options, app.game->overlays, &app.audio_out,
                           app.digest_log.Logger());
    }
    return true;
}

void ApplyRuntimeCliHints(Session& app)
{
    if (app.options.offscreen)
    {
        SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "offscreen");
    }
    if (app.options.hud_mode >= 0)
    {
        constexpr int kMaxHudMode = 4;
        app.settings.metrics_hud_mode = std::clamp(app.options.hud_mode, 0, kMaxHudMode);
        app.settings.show_fps = (app.settings.metrics_hud_mode > 0);
    }
    if (app.options.ui_theme >= 0)
    {
        app.settings.ui_theme = std::clamp(app.options.ui_theme, 0, 1);
    }
    if (app.options.dev_mode)
    {
        app.settings.developer_mode = true;
    }
}

void OnSessionImagesChanged(const OverlayRegistry& registry)
{
    ObserveImagesChanged(registry);
    if (s_session != nullptr)
    {
        s_session->battle_ff.OnImagesChanged(registry);
        s_session->auto_save_area.OnImagesChanged(registry);
    }
}

bool CreateOrResetMachine(Session& app, psx::IDiscSource& disc, psx::CSDL3Video& video)
{
    app.logo_skip.BindMachine(nullptr);
    app.machine.reset();
    app.machine = Machine::Create(disc, *app.game, video);
    if (!app.machine)
    {
        return false;
    }
    app.machine->SetOnImagesChanged(&OnSessionImagesChanged);
    OnSessionImagesChanged(app.machine->Images());
    app.logo_skip.BindMachine(app.machine.get());
    psx::ConfigureMemCards(app.save_dir);
    if (app.async_card_store.Active())
    {
        psx::SetMemCardStore(&app.async_card_store);
    }
    app.vsyncs = 0;
    app.frame = 0;
    app.next_flight_snapshot_frame = 1;
    return true;
}

void SyncMemCardSelection(Session& app)
{
    if (!app.async_card_store.Active())
    {
        return;
    }
    SharedDiskWorker().Flush();
    app.async_card_store.SetCardName(0, app.settings.memcard_slot1);
    app.async_card_store.SetCardName(1, app.settings.memcard_slot2);
    psx::SetMemCardName(0, app.settings.memcard_slot1);
    psx::SetMemCardName(1, app.settings.memcard_slot2);
}

void InstallWindowedServices(Session& app, psx::IDiscSource& disc, psx::CSDL3Video& video)
{
    SharedDiskWorker().Start();
    if (!app.save_dir.empty())
    {
        app.async_card_store.Configure(app.save_dir, &SharedDiskWorker());
        app.async_card_store.SetCardName(0, app.settings.memcard_slot1);
        app.async_card_store.SetCardName(1, app.settings.memcard_slot2);
        psx::SetMemCardStore(&app.async_card_store);
        psx::SetMemCardName(0, app.settings.memcard_slot1);
        psx::SetMemCardName(1, app.settings.memcard_slot2);
    }
    app.input.Install(app.settings_file);
    (void)app.live_audio.Open();
    app.overlay.Install(OverlayConfig{
        .game = app.game,
        .machine = app.machine.get(),
        .disc = &disc,
        .settings = &app.settings,
        .cheats = &app.cheats,
        .metrics = app.hud.Metrics(),
        .input = &app.input,
        .audio = &app.live_audio,
        .reset_machine = [&app, &disc, &video]() -> Machine*
        { return CreateOrResetMachine(app, disc, video) ? app.machine.get() : nullptr; },
        .on_settings_changed =
            [&app]()
        {
            app.features.OnSettingsAll(app.settings, app.options.vanilla);
            SyncMemCardSelection(app);
        },
        .settings_file = app.settings_file,
        .save_dir = app.save_dir,
        .data_dir = app.data_dir,
        .force_fast_cd_load = app.options.fast_cd_load,
        .offscreen = app.options.offscreen,
        .vanilla = app.options.vanilla,
        .initial_surface = app.options.ui_open,
    });
}

void UpdateFlightRuntimeSettings(Session& app) noexcept
{
    CCrashReporter* reporter = app.flight.Reporter();
    if (reporter == nullptr)
    {
        return;
    }
    const CheatSettings cheats = app.cheats.Settings();
    reporter->SetRuntimeSettings(CrashRuntimeSettings{
        .internal_res = psx::GetInternalResolution(),
        .fast_cd_load = psx::IsFastCdLoadEnabled(),
        .vanilla = app.options.vanilla,
        .unthrottled = app.options.unthrottled,
        .fast_forward_active = app.overlay.FastForwardSteps() > 1U,
        .fast_forward_uncapped = app.overlay.IsUncappedFastForward(),
        .fast_forward_speed = app.settings.fast_forward_speed,
        .cheat_no_encounters = cheats.no_random_encounters,
        .cheat_exp_mult = cheats.exp_multiplier,
        .cheat_zenny_mult = cheats.zenny_multiplier,
        .cheat_drop_mult = cheats.drop_rate_multiplier,
    });
}

bool PromptResumeBeforeCrash()
{
    constexpr SDL_MessageBoxButtonData kButtons[] = {
        {SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, 1, "Resume before crash"},
        {SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 0, "Start fresh"},
    };
    const SDL_MessageBoxData data{
        .flags = SDL_MESSAGEBOX_INFORMATION,
        .window = nullptr,
        .title = "Recover Session",
        .message =
            "The previous session ended unexpectedly. Resume from the last automatic backup?",
        .numbuttons = 2,
        .buttons = kButtons,
        .colorScheme = nullptr,
    };
    int choice = 0;
    return SDL_ShowMessageBox(&data, &choice) && choice == 1;
}

void MaybePromptAndRestoreCrashBackup(Session& app)
{
    if (!app.crash_backup.HasPendingPrompt() || !app.machine)
    {
        return;
    }
    app.crash_backup.ClearPendingPrompt();
    if (!PromptResumeBeforeCrash())
    {
        return;
    }
    app.options.load_snapshot = app.crash_backup.BackupPath();
    core::Log::Info("state", "scheduled crash backup restore from \"{}\"",
                    app.crash_backup.BackupPath().string());
}

void ApplyWidescreenFeature(int aspect_mode, int extra_cols)
{
    psx::SetAspectMode(aspect_mode);
    psx::SetWidescreenExtraCols(extra_cols);
}

void ApplyVideoFiltersFeature(int texture_filter, int output_filter, int post_filter, bool linear)
{
    psx::SetTextureFilter(texture_filter);
    psx::SetOutputFilter(output_filter);
    psx::SetPostFilter(post_filter);
    psx::SetPresentLinearFilter(linear);
}

void ApplyTextureScaleFeature(int scale)
{
    psx::SetTextureScale(scale);
}

void ApplyAudioFiltersFeature(void* user, bool low_pass, const std::string& device)
{
    if (auto* audio = static_cast<AudioOut*>(user); audio != nullptr)
    {
        audio->SetLowPassEnabled(low_pass);
        audio->SetDeviceName(device);
    }
}

void RegisterAndEnableFeatures(Session& app)
{
    const GameCheats* hooks =
        app.game != nullptr && !app.options.vanilla ? app.game->cheats : nullptr;
    app.cheats.BindHooks(hooks);
    app.fast_story.BindHooks(hooks);
    app.widescreen.BindApply(&ApplyWidescreenFeature);
    app.video_filters.BindApply(&ApplyVideoFiltersFeature);
    app.texture_scale.BindApply(&ApplyTextureScaleFeature);
    app.audio_filters.BindApply(&ApplyAudioFiltersFeature, &app.live_audio);
    if (app.game != nullptr)
    {
        app.battle_ff.ConfigurePrefixes(app.game->battle_image_prefix, app.game->boss_image_prefix);
        app.auto_save_area.Configure(app.data_dir, app.game->area_image_prefix);
    }
    for (IFeature* f : std::array<IFeature*, 17>{
             &app.cheats, &app.fast_story, &app.rewind, &app.fast_forward, &app.hud, &app.flight,
             &app.input_display, &app.digest_log, &app.screenshot, &app.widescreen,
             &app.video_filters, &app.texture_scale, &app.audio_filters, &app.crash_backup,
             &app.battle_ff, &app.logo_skip, &app.auto_save_area})
    {
        app.features.Register(*f);
    }
    if (!app.options.vanilla)
    {
        app.cheats.Enable();
        app.fast_forward.Enable();
    }
    if (!app.options.shots.empty() || app.options.vram_dump)
    {
        app.screenshot.Enable();
    }
    if (app.options.fast_story && !app.options.vanilla)
    {
        app.settings.fast_story = true;
    }
    app.features.OnSettingsAll(app.settings, app.options.vanilla);
    if (app.crash_backup.IsEnabled() || app.auto_save_area.IsEnabled())
    {
        SharedDiskWorker().Start();
    }
    if (app.crash_backup.IsEnabled())
    {
        app.crash_backup.BeginSession(Windowed(app.options), app.options.vanilla);
        MaybePromptAndRestoreCrashBackup(app);
    }
}

bool PrepareToRun(Session& app, psx::IDiscSource& disc, psx::CSDL3Video& video)
{
    ApplyRuntimeCliHints(app);
    if (app.options.internal_res_given)
    {
        app.settings.internal_res = EffectiveInternalRes(app.options, app.settings);
    }
    psx::SetHeadlessMode(!Windowed(app.options));
    ApplyRuntimeSettings(app.settings, Windowed(app.options) ? &app.live_audio : nullptr);
    app.live_audio.SetOutputMuted(app.options.mute_audio || app.options.headless ||
                                  app.settings.mute_output);
    psx::SetWindowTitle(std::string(app.game->title).c_str());
    if (app.options.headless || app.options.unthrottled || !app.options.dump_at.empty())
    {
        psx::SetVsyncMode(psx::kVsyncLimitless);
    }
    RegisterAndEnableFeatures(app);
    if (Windowed(app.options))
    {
        InstallWindowedServices(app, disc, video);
    }
    if (!OpenTelemetryOutputs(app))
    {
        return false;
    }
    psx::SetFastCdLoad(EffectiveFastCdLoad(app.options, app.settings));
    psx::SetInternalResolution(EffectiveInternalRes(app.options, app.settings));
    UpdateFlightRuntimeSettings(app);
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

bool ReadyToRestoreStartSnapshot(const Session& app, const Machine& machine)
{
    if (!app.load_snapshot_pending || !machine.CanSnapshot())
    {
        return false;
    }
    return app.load_snapshot_min_vsync == 0U ||
           (machine.Images().Installed().size() >= 2U && machine.VSync() >= kPostBootRestoreVSync);
}

void MaybeApplyStartSnapshotAndSimSetup(Session& app, Machine& machine)
{
    if (ReadyToRestoreStartSnapshot(app, machine))
    {
        app.load_snapshot_pending = false;
        const auto bytes = core::ReadFileBytes(app.options.load_snapshot);
        if (!bytes || machine.Restore(*bytes) != psx::SnapshotError::Ok)
        {
            core::Log::Error("snapshot", R"(failed to restore snapshot "{}")",
                             app.options.load_snapshot.string());
            Shutdown(1, "failed to restore snapshot");
            std::_Exit(1);
        }
        else
        {
            app.live_audio.ArmSmoothRamp();
        }
    }
    if (!app.load_snapshot_pending && app.sim_setup_pending && machine.CanSnapshot())
    {
        app.sim_setup_pending = false;
        if (app.game->sim_setup == nullptr || !app.game->sim_setup->Apply())
        {
            core::Log::Error("sim", R"(failed to apply simulation setup "{}")",
                             app.options.sim_setup.string());
            Shutdown(1, "failed to apply simulation setup");
            std::_Exit(1);
        }
    }
}

bool CaptureMachineSnapshot(const Machine& machine, SnapshotFileWriter& writer,
                            const std::filesystem::path& path, IFileWorker* worker)
{
    if (path.empty())
    {
        return false;
    }
    core::ScratchLease lease;
    lease.Acquire();
    core::ArenaScope scope(core::SharedScratchArena());
    std::span<const std::uint8_t> view;
    if (machine.SnapshotToArena(core::SharedScratchArena(), view) != psx::SnapshotError::Ok)
    {
        writer.DiscardScratch();
        return false;
    }
    return writer.Commit(path, worker, view);
}

void MaybeCaptureCrashBackup(Session& app, const Machine& machine, const VBlankStep& step)
{
    if (!step.presented || !machine.CanSnapshot())
    {
        return;
    }
    const std::size_t img_count = machine.Images().Installed().size();
    if (!app.crash_backup.ShouldCapture(step.vsync, img_count))
    {
        return;
    }
    if (CaptureMachineSnapshot(machine, app.crash_backup.Writer(), app.crash_backup.BackupPath(),
                               &SharedDiskWorker()))
    {
        app.crash_backup.RecordCapture(step.vsync, img_count);
    }
}

void MaybeCaptureAreaAutoSave(Session& app, const Machine& machine, const VBlankStep& step)
{
    if (!step.presented || !machine.CanSnapshot() || !app.auto_save_area.ShouldCapture(step.vsync))
    {
        return;
    }
    if (CaptureMachineSnapshot(machine, app.auto_save_area.Writer(), app.auto_save_area.SavePath(),
                               &SharedDiskWorker()))
    {
        app.auto_save_area.MarkCaptured();
    }
}

void MaybeCaptureFlightSnapshot(Session& app, const Machine& machine, const VBlankStep& step)
{
    CCrashReporter* reporter = app.flight.Reporter();
    if (reporter == nullptr || !reporter->CapturesSnapshots() || !step.presented ||
        step.frame < app.next_flight_snapshot_frame || !machine.CanSnapshot())
    {
        return;
    }
    auto& buf = reporter->NextSnapshotBuffer();
    if (machine.Snapshot(buf) == psx::SnapshotError::Ok)
    {
        reporter->PublishSnapshot(step.vsync, step.frame);
        app.next_flight_snapshot_frame = step.frame + kDefaultSnapshotIntervalFrames;
    }
}

void ObserveVBlank(Session& app, const Machine& machine, const VBlankStep& step)
{
    const auto vblank = static_cast<std::int64_t>(step.vsync);
    app.spu_log.Advance();
    if (DigestLogger* digest = app.digest_log.Logger(); digest != nullptr && digest->IsOpen())
    {
        digest->RecordVBlank(step.vsync, machine.Audio());
    }
    if (!app.options.save_snapshot.empty() && app.options.frames > 0 &&
        vblank >= app.options.frames)
    {
        if (!machine.CanSnapshot())
        {
            return;
        }
        TryWriteSaveSnapshot(app, 0);
    }
    app.observer.OnVBlank(vblank, machine.Frame().display_on);
    DumpDueVram(app, vblank);
}

unsigned TurboSpeed(const Session& app)
{
    if (app.options.vanilla || app.options.turbo < kMinFastForwardSpeed)
    {
        return 0U;
    }
    return std::min(app.options.turbo, kMaxFastForwardSpeed);
}

void RecordFlightVBlank(Session& app, std::uint64_t vsync, std::uint16_t port1)
{
    if (CCrashReporter* reporter = app.flight.Reporter(); reporter != nullptr)
    {
        reporter->RecordVBlank(vsync, port1);
    }
}

void NoteFlightFrame(Session& app, std::int64_t frame)
{
    if (CCrashReporter* reporter = app.flight.Reporter(); reporter != nullptr)
    {
        reporter->NoteFrame(frame);
    }
}

VBlankStep StepBatch(Session& app, Machine& machine, const Pads& pads, unsigned substeps,
                     unsigned audio_factor)
{
    UpdateFlightRuntimeSettings(app);
    VBlankStep step{.vsync = machine.VSync(),
                    .frame = machine.FrameCount(),
                    .presented = false,
                    .running = true};
    bool any_presented = false;
    constexpr float kNsPerUs = 1000.0F;
    for (unsigned s = 0; s < substeps; ++s)
    {
        RecordFlightVBlank(app, machine.VSync(), pads.port1);
        const auto step_t0 = std::chrono::steady_clock::now();
        step = machine.RunVBlank(pads);
        const auto step_t1 = std::chrono::steady_clock::now();
        const auto step_ns =
            std::chrono::duration_cast<std::chrono::nanoseconds>(step_t1 - step_t0).count();
        app.live_audio.SetStepStats(static_cast<float>(step_ns) / kNsPerUs, psx::ActiveSpuVoices());
        if (step.running)
        {
            const std::span<const std::int16_t> pcm = machine.Audio();
            app.live_audio.PushVBlank(pcm, audio_factor);
            app.audio_out.Write(pcm);
            MaybeApplyStartSnapshotAndSimSetup(app, machine);
        }
        NoteFlightFrame(app, step.frame);
        if (step.running)
        {
            ObserveVBlank(app, machine, step);
        }
        any_presented = any_presented || step.presented;
        if (!step.running)
        {
            break;
        }
    }
    step.presented = any_presented;
    if (step.running)
    {
        MaybeCaptureFlightSnapshot(app, machine, step);
        MaybeCaptureCrashBackup(app, machine, step);
        MaybeCaptureAreaAutoSave(app, machine, step);
    }
    return step;
}

void LogFirstFrame(bool& first_frame, bool presented, std::chrono::steady_clock::time_point started)
{
    if (!first_frame || !presented)
    {
        return;
    }
    first_frame = false;
    const auto elapsed = std::chrono::steady_clock::now() - started;
    core::Log::Info("game", "ready in {} ms",
                    std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count());
}

void PaceDisplayIfNeeded(const FrameClock& clock, const StepPlan& plan, bool uncapped_ff,
                         std::chrono::steady_clock::time_point frame_start)
{
    if (uncapped_ff || psx::GetVideoStats().driver_vsync)
    {
        return;
    }
    const auto spent_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
                              std::chrono::steady_clock::now() - frame_start)
                              .count();
    const std::int64_t sleep_ns =
        std::clamp<std::int64_t>(plan.time_to_next_tick_ns - spent_ns, 0, clock.VBlankDurationNs());
    if (sleep_ns > 0)
    {
        SDL_DelayPrecise(static_cast<Uint64>(sleep_ns));
    }
}

unsigned FastForwardSpeed(const Session& app)
{
    const unsigned turbo = TurboSpeed(app);
    if (turbo != 0U)
    {
        return turbo;
    }
    return std::max(app.overlay.FastForwardSteps(), app.battle_ff.ActiveSteps());
}

bool IsFastForwardUncapped(const Session& app)
{
    return app.overlay.IsUncappedFastForward() || app.battle_ff.IsUncapped();
}

unsigned AudioDecimationFor(const Session& app, bool uncapped)
{
    const unsigned speed = FastForwardSpeed(app);
    return (uncapped && speed < kUncappedAudioDecimation) ? kUncappedAudioDecimation : speed;
}

unsigned PlanPacedVBlanks(const Session& app, FrameClock& clock, bool uncapped_ff,
                          std::int64_t dt_ns, StepPlan& plan)
{
    constexpr unsigned kMaxFastForwardBatchVBlanks = 16U;
    clock.SetVideoStandard(psx::IsPalVideoMode() ? VideoStandard::Pal : VideoStandard::Ntsc);
    if (uncapped_ff)
    {
        clock.Reset();
        return FastForwardSpeed(app);
    }
    const unsigned ff_speed = FastForwardSpeed(app);
    clock.SetSpeedRatio(1, 1);
    plan = clock.Advance(dt_ns);
    return std::min(plan.vblanks * ff_speed, kMaxFastForwardBatchVBlanks);
}

FrameSample CaptureFrameSample(const Session& app, float total_ms, float sim_ms,
                               float present_wall_ms, float pace_ms, unsigned vblanks)
{
    const psx::VideoStats vs = psx::GetVideoStats();
    const psx::AudioStats as = app.live_audio.Stats();
    const auto gpu_ms = static_cast<float>(vs.draw_time_ms);
    const float present_overhead_ms = std::max(0.0F, present_wall_ms - gpu_ms);
    return FrameSample{
        .total_ms = total_ms,
        .sim_ms = sim_ms,
        .gpu_ms = gpu_ms,
        .present_ms = present_overhead_ms,
        .pace_ms = pace_ms,
        .audio_fill_ms = as.ring_fill_ms,
        .spu_pull_us = as.spu_pull_us,
        .vblanks = vblanks,
        .gpu_batches = vs.gpu_batches,
        .gpu_tris = vs.gpu_triangles,
        .gpu_hazards = vs.gpu_hazard_flushes,
    };
}

bool ShouldSleepBeforePacedStep(unsigned vblanks, bool uncapped_ff, const StepPlan& plan)
{
    return vblanks == 0U && !uncapped_ff && !psx::GetVideoStats().driver_vsync &&
           plan.time_to_next_tick_ns > 0;
}

FrameSample PresentPacedFrame(const Session& app, psx::CSDL3Video& video, FrameClock& clock,
                              const StepPlan& plan, bool uncapped_ff, unsigned vblanks,
                              bool flush_pending, std::chrono::steady_clock::time_point sim_start,
                              std::chrono::steady_clock::time_point& prev_frame_tp)
{
    const auto present_start = std::chrono::steady_clock::now();
    video.Present(flush_pending);
    const auto present_end = std::chrono::steady_clock::now();
    PaceDisplayIfNeeded(clock, plan, uncapped_ff, sim_start);
    const auto after_tp = std::chrono::steady_clock::now();
    const auto total_ms = static_cast<float>(
        std::chrono::duration<double, std::milli>(after_tp - prev_frame_tp).count());
    const auto sim_ms = static_cast<float>(
        std::chrono::duration<double, std::milli>(present_start - sim_start).count());
    const auto present_wall_ms = static_cast<float>(
        std::chrono::duration<double, std::milli>(present_end - present_start).count());
    const auto pace_ms = static_cast<float>(
        std::chrono::duration<double, std::milli>(after_tp - present_end).count());
    prev_frame_tp = after_tp;
    BOF3_FRAME_MARK();
    return CaptureFrameSample(app, total_ms, sim_ms, present_wall_ms, pace_ms, vblanks);
}

std::int64_t PacedClockDeltaNs(bool first_frame, const FrameClock& clock,
                               std::chrono::steady_clock::time_point sim_start,
                               std::chrono::steady_clock::time_point& prev_clock_tp)
{
    const std::int64_t dt_ns =
        first_frame
            ? clock.VBlankDurationNs()
            : std::chrono::duration_cast<std::chrono::nanoseconds>(sim_start - prev_clock_tp)
                  .count();
    prev_clock_tp = sim_start;
    return dt_ns;
}

void MaybeRestoreSuspendState(Session& app, Machine& machine, bool& suspend_restore_pending)
{
    if (suspend_restore_pending && machine.CanSnapshot())
    {
        suspend_restore_pending = !TryRestoreSuspendState(app, machine);
    }
}

void StepPausedPacedFrame(Session& app, FrameClock& clock, std::uint16_t& latched_port1,
                          std::chrono::steady_clock::time_point& prev_clock_tp,
                          std::chrono::steady_clock::time_point& prev_frame_tp)
{
    clock.SetPaused(true);
    clock.Reset();
    latched_port1 = 0U;
    app.overlay.StepPaused();
    prev_clock_tp = prev_frame_tp = std::chrono::steady_clock::now();
}

bool IsUncappedPacedMode(const Session& app)
{
    return app.options.unthrottled || IsFastForwardUncapped(app) ||
           app.settings.vsync_mode == psx::kVsyncLimitless;
}

struct PacedLoopState
{
    FrameClock clock;
    std::uint16_t latched_port1 = 0U;
    bool first_frame = true;
    bool suspend_restore_pending = true;
    bool ff_vsync_overridden = false;
    std::chrono::steady_clock::time_point prev_clock_tp = std::chrono::steady_clock::now();
    std::chrono::steady_clock::time_point prev_frame_tp = prev_clock_tp;
};

class IHost
{
public:
    virtual ~IHost() = default;
    [[nodiscard]] virtual bool ShouldQuit() const = 0;
    virtual bool HandlePaused(Session& app) = 0;
    virtual unsigned PlanTicks(Session& app, bool& should_sleep) = 0;
    [[nodiscard]] virtual unsigned AudioDecimation() const = 0;
    virtual Pads PollInput(Session& app) = 0;
    virtual void AfterStep(Session& app, Machine& machine, const VBlankStep& step) = 0;
    virtual FrameSample Present(Session& app, unsigned vblanks, const VBlankStep& step) = 0;
    virtual void AfterTick(Session& app, const VBlankStep& step, unsigned vblanks,
                           const FrameSample& sample) = 0;
};

class CWindowHost final : public IHost
{
public:
    CWindowHost(psx::CSDL3Video& video, std::chrono::steady_clock::time_point started)
        : m_video(video), m_started(started),
          m_state{.clock =
                      FrameClock(psx::IsPalVideoMode() ? VideoStandard::Pal : VideoStandard::Ntsc)}
    {
    }

    ~CWindowHost() override
    {
        if (m_state.ff_vsync_overridden)
        {
            psx::SetVsyncMode(m_saved_vsync_mode);
        }
    }

    [[nodiscard]] bool ShouldQuit() const override
    {
        psx::PollHostEvents();
        return psx::QuitRequested();
    }

    bool HandlePaused(Session& app) override
    {
        if (!app.overlay.IsPaused())
        {
            if (CCrashReporter* reporter = app.flight.Reporter(); reporter != nullptr)
            {
                reporter->SetPaused(false);
            }
            m_state.clock.SetPaused(false);
            return false;
        }
        RestoreVsyncIfOverridden();
        if (CCrashReporter* reporter = app.flight.Reporter(); reporter != nullptr)
        {
            reporter->SetPaused(true);
        }
        StepPausedPacedFrame(app, m_state.clock, m_state.latched_port1, m_state.prev_clock_tp,
                             m_state.prev_frame_tp);
        return true;
    }

    unsigned PlanTicks(Session& app, bool& should_sleep) override
    {
        psx::PollHostEvents();
        m_router = app.input.PollRouter();
        if (!app.options.vanilla)
        {
            app.overlay.PollFastForward(m_router);
        }
        m_uncapped_ff = IsUncappedPacedMode(app);
        m_audio_factor = AudioDecimationFor(app, m_uncapped_ff);
        SyncFastForwardVsync(app);
        m_sim_start = std::chrono::steady_clock::now();
        const std::int64_t clock_dt_ns = PacedClockDeltaNs(m_state.first_frame, m_state.clock,
                                                           m_sim_start, m_state.prev_clock_tp);
        m_plan = StepPlan{};
        const unsigned vblanks =
            PlanPacedVBlanks(app, m_state.clock, m_uncapped_ff, clock_dt_ns, m_plan);
        if (ShouldSleepBeforePacedStep(vblanks, m_uncapped_ff, m_plan))
        {
            const std::int64_t sleep_ns = std::clamp<std::int64_t>(
                m_plan.time_to_next_tick_ns, 0, m_state.clock.VBlankDurationNs());
            SDL_DelayPrecise(static_cast<Uint64>(sleep_ns));
            should_sleep = true;
            return 0U;
        }
        should_sleep = false;
        return vblanks;
    }

    Pads PollInput(Session& app) override
    {
        if (app.options.soak_seed != 0 || !app.options.input_script.empty())
        {
            return ResolveScriptOrSoakPads(app, Pads{.port1 = m_router.game_pad});
        }
        m_state.latched_port1 =
            static_cast<std::uint16_t>(m_state.latched_port1 | m_router.game_pad);
        return Pads{.port1 = m_state.latched_port1};
    }

    void AfterStep(Session& app, Machine& machine, const VBlankStep& step) override
    {
        m_state.latched_port1 = step.presented ? 0U : m_state.latched_port1;
        MaybeRestoreSuspendState(app, machine, m_state.suspend_restore_pending);
    }

    FrameSample Present(Session& app, unsigned vblanks, const VBlankStep& step) override
    {
        return PresentPacedFrame(app, m_video, m_state.clock, m_plan, m_uncapped_ff, vblanks,
                                 step.presented, m_sim_start, m_state.prev_frame_tp);
    }

    void AfterTick(Session& app, const VBlankStep& step, unsigned vblanks,
                   const FrameSample& sample) override
    {
        if (vblanks > 0U)
        {
            app.vsyncs = static_cast<std::int64_t>(step.vsync);
            app.frame = step.frame;
            app.overlay.AfterVBlank(m_router, true, sample);
            app.observer.OnTick(sample, step.presented);
            LogFirstFrame(m_state.first_frame, step.presented, m_started);
        }
        else
        {
            app.overlay.AfterVBlank(m_router, true, sample);
        }
    }

    [[nodiscard]] unsigned AudioDecimation() const override { return m_audio_factor; }

private:
    void SyncFastForwardVsync(const Session& app)
    {
        const bool want_limitless = IsFastForwardUncapped(app);
        if (want_limitless && !m_state.ff_vsync_overridden)
        {
            m_saved_vsync_mode = app.settings.vsync_mode;
            m_state.ff_vsync_overridden = true;
            psx::SetVsyncMode(psx::kVsyncLimitless);
        }
        else if (!want_limitless && m_state.ff_vsync_overridden)
        {
            m_state.ff_vsync_overridden = false;
            psx::SetVsyncMode(app.settings.vsync_mode);
        }
    }

    void RestoreVsyncIfOverridden()
    {
        if (m_state.ff_vsync_overridden)
        {
            m_state.ff_vsync_overridden = false;
            psx::SetVsyncMode(m_saved_vsync_mode);
        }
    }

    psx::CSDL3Video& m_video;
    std::chrono::steady_clock::time_point m_started;
    PacedLoopState m_state;
    RouterOutput m_router{};
    StepPlan m_plan{};
    bool m_uncapped_ff = false;
    unsigned m_audio_factor = 1U;
    int m_saved_vsync_mode = psx::kVsyncAuto;
    std::chrono::steady_clock::time_point m_sim_start = std::chrono::steady_clock::now();
};

class CHeadlessHost final : public IHost
{
public:
    CHeadlessHost(psx::CSDL3Video& video, std::chrono::steady_clock::time_point started)
        : m_video(video), m_started(started)
    {
    }

    [[nodiscard]] bool ShouldQuit() const override { return psx::QuitRequested(); }

    bool HandlePaused(Session& app) override
    {
        (void)app;
        return false;
    }

    unsigned PlanTicks(Session& app, bool& should_sleep) override
    {
        should_sleep = false;
        m_sim_start = std::chrono::steady_clock::now();
        m_turbo = std::max(1U, TurboSpeed(app));
        return m_turbo;
    }

    [[nodiscard]] unsigned AudioDecimation() const override { return m_turbo; }

    Pads PollInput(Session& app) override
    {
        if (app.vsyncs == 0)
        {
            return m_pads;
        }
        return ResolveScriptOrSoakPads(app, m_pads);
    }

    void AfterStep(Session& app, Machine& machine, const VBlankStep& step) override
    {
        (void)app;
        (void)machine;
        (void)step;
    }

    FrameSample Present(Session& app, unsigned vblanks, const VBlankStep& step) override
    {
        (void)step;
        m_video.Present(true);
        const auto after_tp = std::chrono::steady_clock::now();
        const auto total_ms = static_cast<float>(
            std::chrono::duration<double, std::milli>(after_tp - m_prev_frame_tp).count());
        const auto step_ms = static_cast<float>(
            std::chrono::duration<double, std::milli>(after_tp - m_sim_start).count());
        m_prev_frame_tp = after_tp;
        const psx::VideoStats vs = psx::GetVideoStats();
        const psx::AudioStats as = app.live_audio.Stats();
        const auto gpu_ms = static_cast<float>(vs.draw_time_ms);
        const float present_ms = std::max(0.0F, total_ms - gpu_ms);
        const float sim_ms = std::max(0.0F, step_ms - present_ms);
        return FrameSample{
            .total_ms = total_ms,
            .sim_ms = sim_ms,
            .gpu_ms = gpu_ms,
            .present_ms = present_ms,
            .audio_fill_ms = as.ring_fill_ms,
            .spu_pull_us = as.spu_pull_us,
            .vblanks = vblanks,
            .gpu_batches = vs.gpu_batches,
            .gpu_tris = vs.gpu_triangles,
            .gpu_hazards = vs.gpu_hazard_flushes,
        };
    }

    void AfterTick(Session& app, const VBlankStep& step, unsigned vblanks,
                   const FrameSample& sample) override
    {
        (void)vblanks;
        app.vsyncs = static_cast<std::int64_t>(step.vsync);
        app.frame = step.frame;
        const RouterOutput router = app.input.PollRouter();
        app.overlay.AfterVBlank(router, step.presented, sample);
        app.observer.OnTick(sample, step.presented);
        m_pads = ResolveScriptOrSoakPads(app, Pads{.port1 = router.game_pad});
        LogFirstFrame(m_first_frame, step.presented, m_started);
    }

private:
    psx::CSDL3Video& m_video;
    std::chrono::steady_clock::time_point m_started;
    std::chrono::steady_clock::time_point m_prev_frame_tp = std::chrono::steady_clock::now();
    std::chrono::steady_clock::time_point m_sim_start = m_prev_frame_tp;
    Pads m_pads{};
    unsigned m_turbo = 1U;
    bool m_first_frame = true;
};

class CApp
{
public:
    CApp(Session& app, IHost& host) : m_app(app), m_host(host) {}

    void Run()
    {
        while (Tick())
        {
        }
    }

    bool Tick()
    {
        if (m_host.ShouldQuit())
        {
            return false;
        }
        if (m_host.HandlePaused(m_app))
        {
            m_turbo_confirm.Reset();
            return true;
        }
        if (!m_app.machine)
        {
            return false;
        }
        bool should_sleep = false;
        const unsigned vblanks = m_host.PlanTicks(m_app, should_sleep);
        if (should_sleep)
        {
            return true;
        }
        VBlankStep step{
            .vsync = static_cast<std::uint64_t>(m_app.vsyncs),
            .frame = m_app.frame,
            .presented = false,
            .running = true,
        };
        if (vblanks > 0U && !StepVBlanks(vblanks, step))
        {
            return false;
        }
        const FrameSample sample = m_host.Present(m_app, vblanks, step);
        m_host.AfterTick(m_app, step, vblanks, sample);
        return true;
    }

private:
    bool StepVBlanks(unsigned vblanks, VBlankStep& step)
    {
        bool any_presented = false;
        const unsigned audio_factor = m_host.AudioDecimation();
        for (unsigned s = 0; s < vblanks; ++s)
        {
            Pads step_pads = m_host.PollInput(m_app);
            step_pads.port1 = m_turbo_confirm.Apply(
                step_pads.port1, Windowed(m_app.options) && m_app.settings.turbo_confirm,
                m_app.frame, psx::PadBit::kCross);
            m_app.features.OnInputAll(FeatureInputContext{
                .port1 = &step_pads.port1,
                .frame = m_app.frame,
                .windowed = Windowed(m_app.options),
            });
            m_app.features.OnVBlankAll(FeatureVBlankContext{
                .frame = m_app.frame,
                .vsync = static_cast<std::uint64_t>(m_app.vsyncs),
                .presented = false,
                .before_step = true,
            });
            step = StepBatch(m_app, *m_app.machine, step_pads, 1U, audio_factor);
            m_app.features.OnVBlankAll(FeatureVBlankContext{
                .frame = step.frame,
                .vsync = step.vsync,
                .presented = step.presented,
                .before_step = false,
            });
            any_presented = any_presented || step.presented;
            m_app.vsyncs = static_cast<std::int64_t>(step.vsync);
            m_app.frame = step.frame;
            if (!step.running)
            {
                step.presented = any_presented;
                return false;
            }
        }
        step.presented = any_presented;
        m_host.AfterStep(m_app, *m_app.machine, step);
        return true;
    }

    Session& m_app;
    IHost& m_host;
    TurboConfirm m_turbo_confirm{};
};

void RunGame(Session& app, psx::CSDL3Video& video, std::chrono::steady_clock::time_point started)
{
    if (Windowed(app.options))
    {
        CWindowHost host(video, started);
        CApp(app, host).Run();
    }
    else
    {
        CHeadlessHost host(video, started);
        CApp(app, host).Run();
    }
}

std::filesystem::path ResolveCrashRoot(const Session& app)
{
    if (!app.options.crash_dir.empty())
    {
        return app.options.crash_dir;
    }
    if (!app.options.out_dir.empty())
    {
        return app.options.out_dir;
    }
    if (!app.data_dir.empty())
    {
        return app.data_dir / "crashes";
    }
    return "crashes";
}

std::filesystem::path ResolveBackupDir(const Session& app)
{
    if (!app.options.out_dir.empty())
    {
        return app.options.out_dir;
    }
    if (const auto exe_dir = ExecutableDir(); !exe_dir.empty())
    {
        return exe_dir;
    }
    return app.data_dir;
}

void StartFlightRecorder(Session& app, const psx::IDiscSource& disc)
{
    app.crash_backup.Configure(ResolveBackupDir(app));
    const std::filesystem::path disc_path = !disc.Cue().empty() ? disc.Cue() : app.options.disc;
    app.flight.Configure(CrashReporterConfig{
        .crash_root = ResolveCrashRoot(app),
        .executable = app.executable,
        .disc = disc_path,
        .record_input_out = app.options.record_input,
        .backup_state_path = app.crash_backup.BackupPath(),
        .hang_timeout_seconds = app.options.hang_timeout,
        .install_handlers = true,
        .capture_snapshots = !app.options.vanilla,
        .on_hang_exit = &ObserveFinish,
    });
    app.flight.Enable();
}

bool PrepareInitialSimOptions(Session& app)
{
    if (!app.options.load_snapshot.empty())
    {
        app.load_snapshot_pending = true;
        if (const auto bytes = core::ReadFileBytes(app.options.load_snapshot))
        {
            psx::SnapshotReader reader;
            if (psx::SnapshotReader::Open(*bytes, reader) == psx::SnapshotError::Ok &&
                reader.Header().vsync_count >= kPostBootSnapshotVSync)
            {
                app.load_snapshot_min_vsync = reader.Header().vsync_count;
            }
        }
    }
    if (app.options.sim_setup.empty())
    {
        return true;
    }
    if (app.game->sim_setup == nullptr)
    {
        core::Log::Error("sim", "simulation harness is disabled in this build");
        return false;
    }
    std::string sim_err;
    if (!app.game->sim_setup->Load(app.options.sim_setup, sim_err))
    {
        core::Log::Error("sim", "cannot read \"{}\": {}", app.options.sim_setup.string(), sim_err);
        return false;
    }
    app.sim_setup_pending = app.game->sim_setup->Active();
    return true;
}

int RunSession(Session& app, std::chrono::steady_clock::time_point started)
{
    const auto settings_dir = SettingsDir(app.game->config_name);
    app.save_dir = psx::ResolveSaveDir(
        settings_dir, app.options.vanilla || !Windowed(app.options) || app.options.offscreen);
    app.data_dir = IsPortableMode() ? settings_dir : app.save_dir;
    const auto disc = OpenDisc(app, settings_dir);
    if (!disc)
    {
        return kUsageExitCode;
    }
    StartFlightRecorder(app, *disc);
    psx::CSDL3Video& video = psx::DefaultVideo();
    if (!CreateOrResetMachine(app, *disc, video))
    {
        Fatal(app,
              std::format("The game could not start. Start {} again; if it keeps failing, check "
                          "that the disc is intact.",
                          app.game->config_name));
        return 1;
    }
    ReportMissingBodies(app.machine->Images(), app.options.list_missing);
    if (app.options.load_only || app.options.list_missing)
    {
        app.machine.reset();
        return 0;
    }
    if (!PrepareToRun(app, *disc, video))
    {
        app.machine.reset();
        Fatal(app,
              std::format("The game could not set up its window or sound. Close other programs "
                          "that use them and start {} again.",
                          app.game->config_name));
        return 1;
    }
    if (!PrepareInitialSimOptions(app))
    {
        app.machine.reset();
        return kUsageExitCode;
    }
    RunGame(app, video, started);
    app.features.DisableAll();
    if (app.machine)
    {
        TrySaveSuspendState(app, *app.machine);
        app.machine.reset();
    }
    Shutdown(0, "the game returned");
    return 0;
}

class ScopedSessionGuard
{
public:
    explicit ScopedSessionGuard(Session& session) { s_session = &session; }

    ~ScopedSessionGuard() { s_session = nullptr; }

    ScopedSessionGuard(const ScopedSessionGuard&) = delete;
    ScopedSessionGuard& operator=(const ScopedSessionGuard&) = delete;
};

int RunDecodeCrashCli(const std::filesystem::path& path)
{
    std::string status;
    if (!SymbolizeCrashBundle(path, {}, &status))
    {
        std::fprintf(stderr, "bof3: cannot decode crash bundle \"%s\": %s\n", path.string().c_str(),
                     status.c_str());
        return 1;
    }
    std::error_code ec;
    const std::filesystem::path bt_path =
        std::filesystem::is_directory(path, ec) ? (path / "backtrace.txt") : path;
    if (const auto bytes = core::ReadFileBytes(bt_path, &status))
    {
        std::fwrite(bytes->data(), 1U, bytes->size(), stdout);
    }
    return 0;
}

}

int Run(int argc, char** argv, const Game& game)
{
    const auto started = std::chrono::steady_clock::now();
    auto app = std::make_unique<Session>();
    app->game = &game;
    app->executable = argc > 0 ? std::filesystem::path(argv[0]) : std::filesystem::path("bof3");
    app->options = ParseOptions(argc, argv);
    if (!app->options.parse_error.empty())
    {
        const std::string msg = std::format("{}: {}\n", game.config_name, app->options.parse_error);
        std::fputs(msg.c_str(), stderr);
        return kUsageExitCode;
    }
    if (app->options.version)
    {
        const BuildInfo& build = GetBuildInfo();
        const std::string ver =
            std::format("{} ({} {})\n", game.config_name, build.git_commit, build.build_type);
        std::fputs(ver.c_str(), stdout);
        return 0;
    }
    if (app->options.help || app->options.help_all)
    {
        std::fputs(HelpText(app->options.help_all, game).c_str(), stdout);
        return 0;
    }
    if (!app->options.save_cmd.empty())
    {
        return RunSaveCli(app->options);
    }
    if (!app->options.decode_crash.empty())
    {
        return RunDecodeCrashCli(app->options.decode_crash);
    }
    if (app->options.doctor)
    {
        return RunDoctor(app->options, game);
    }
    app->soak_state = static_cast<std::uint32_t>(app->options.soak_seed);
    const ScopedSessionGuard guard(*app);
    if (!LoadInputScript(*app))
    {
        return kUsageExitCode;
    }
    InstallSDLLog();
    app->observer.Start(app->options, game.overlays, &app->audio_out, nullptr);
    return RunSession(*app, started);
}

}
