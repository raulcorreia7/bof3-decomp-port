#include "psx/cd.h"
#include "psx/disc.h"
#include "psx/memcard.h"
#include "psx/snapshot.h"

#include "core/fs.h"
#include "core/log.h"
#if BOF3_FEATURE_CHEATS
#include "engine/cheats.h"
#endif
#if BOF3_FEATURE_CRASH_RECORDER
#include "engine/crash.h"
#endif
#include "core/math.h"
#include "engine/features.h"
#include "engine/keybindings.h"
#include "engine/metrics.h"
#include "engine/options.h"
#include "engine/overlay.h"
#include "engine/settings_table.h"
#include "engine/worker.h"
#include "frontend/digest_log.h"
#include "frontend/host.h"
#include "frontend/video_sdl3.h"
#include "machine/game.h"
#include "machine/images.h"
#include "machine/machine.h"
#include "machine/overlay_registry.h"
#include "session.h"
#include <SDL3/SDL_hints.h>
#include <SDL3/SDL_log.h>
#include <SDL3/SDL_messagebox.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <memory>
#include <optional>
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
constexpr std::string_view kPsyzMarkers = "DIWE";
constexpr std::uint64_t kPostBootSnapshotVSync = 590U;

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

std::string VerifyDiscOrSentence(psx::IDiscSource& disc, const machine::Game& game)
{
    const psx::DiscVerifyResult res = psx::VerifyDisc(disc, game.serial, game.boot_exe);
    return res.ok ? std::string{} : WrongDiscSentence(res.found_serial, game, res.reason);
}

std::unique_ptr<psx::IDiscSource> OpenChosen(const std::filesystem::path& path,
                                             const machine::Game& game, std::string& problem)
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
    problem = VerifyDiscOrSentence(*disc, game);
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
                                                     const machine::Game& game,
                                                     std::string& problem)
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
    problem = VerifyDiscOrSentence(*disc, game);
    if (!problem.empty())
    {
        core::Log::Error("disc", R"("{}" is not the supported disc: {})", disc->Describe(),
                         problem);
        return nullptr;
    }
    return disc;
}

Settings VanillaSettings()
{
    Settings settings;
    ApplyVanillaSettings(settings);
    return settings;
}

std::filesystem::path WritableSettingsFile(const Options& options, const machine::Game& game,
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
        app.observer.SetDigestLogger(app.digest_log.Logger());
    }
    return true;
}

void ApplyRuntimeCliHints(Session& app)
{
    if (app.options.offscreen)
    {
        SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "offscreen");
    }
#if BOF3_FEATURE_HUD
    if (app.options.hud_mode >= 0)
    {
        constexpr int kMaxHudMode = 4;
        app.settings.metrics_hud_mode = core::Clamp(app.options.hud_mode, 0, kMaxHudMode);
        app.settings.show_fps = (app.settings.metrics_hud_mode > 0);
    }
#endif
    if (app.options.dev_mode)
    {
        app.settings.developer_mode = true;
    }
}

void OnSessionImagesChanged(const machine::OverlayRegistry& registry, void* user)
{
    if (auto* app = static_cast<Session*>(user); app != nullptr)
    {
        app->observer.OnImagesChanged(registry);
#if BOF3_FEATURE_BATTLE_FAST_FORWARD
        app->battle_ff.OnImagesChanged(registry);
#endif
#if BOF3_FEATURE_AUTO_SAVE_AREA
        app->auto_save_area.OnImagesChanged(registry);
#endif
    }
}

void SyncMemCardSelection(Session& app)
{
    if (!app.async_card_store.Active())
    {
        return;
    }
    const std::array<std::string_view, 2> names = {app.settings.memcard_slot1,
                                                   app.settings.memcard_slot2};
    for (int port = 0; port < 2; ++port)
    {
        const std::string_view raw = names[static_cast<std::size_t>(port)];
        const std::string normalized = psx::CDiskCardStore::NormalizeCardName(port, raw);
        if (app.async_card_store.CardName(port) == normalized)
        {
            continue;
        }
        SharedDiskWorker().Flush();
        app.async_card_store.SetCardName(port, raw);
        psx::SetMemCardName(port, raw);
    }
}

machine::Machine* ResetMachineForOverlay(Session& app, psx::IDiscSource& disc,
                                         frontend::CSDL3Video& video)
{
    return CreateOrResetMachine(app, disc, video) ? app.machine.get() : nullptr;
}

machine::Machine* ResetToTitleForOverlay(Session& app, psx::IDiscSource& disc,
                                         frontend::CSDL3Video& video)
{
    if (!CreateOrResetMachine(app, disc, video))
    {
        return nullptr;
    }
    app.machine->SetSkipLogo(true);
    return app.machine.get();
}

void OnOverlaySettingsChanged(Session& app)
{
    app.features.OnSettingsAll(app.settings, app.options.vanilla);
    SyncMemCardSelection(app);
}

void InstallWindowedServices(Session& app, psx::IDiscSource& disc, frontend::CSDL3Video& video)
{
    SharedDiskWorker().Start();
    if (!app.save_dir.empty())
    {
        app.async_card_store.Configure(app.save_dir, &SharedDiskWorker());
        app.async_card_store.SetCardName(0, app.settings.memcard_slot1);
        app.async_card_store.SetCardName(1, app.settings.memcard_slot2);
        psx::SetMemCardStore(&app.async_card_store);
    }
    app.input.Install(app.settings_file);
    if (!app.options.offscreen && !app.options.mute_audio)
    {
        (void)app.live_audio.Open();
    }
    app.overlay.Install(OverlayConfig{
        .game = app.game,
        .machine = app.machine.get(),
        .disc = &disc,
        .settings = &app.settings,
#if BOF3_FEATURE_CHEATS
        .cheats = &app.cheats,
#endif
#if BOF3_FEATURE_HUD
        .metrics = [&app]() -> MetricsTracker* { return app.hud.Metrics(); },
#endif
        .input = &app.input,
        .audio = &app.live_audio,
        .reset_machine = [&app, &disc, &video]() -> machine::Machine*
        { return ResetMachineForOverlay(app, disc, video); },
        .reset_to_title = [&app, &disc, &video]() -> machine::Machine*
        { return ResetToTitleForOverlay(app, disc, video); },
#if BOF3_FEATURE_REWIND
        .rewind_buffer = [&app]() -> core::RewindBuffer* { return app.rewind.Buffer(); },
#endif
        .on_settings_changed = [&app]() { OnOverlaySettingsChanged(app); },
        .settings_file = app.settings_file,
        .launch_overrides = &app.launch_overrides,
        .save_dir = app.save_dir,
        .data_dir = app.data_dir,
#if BOF3_FEATURE_FAST_CD_LOAD
        .force_fast_cd_load = app.options.fast_cd_load,
#endif
        .offscreen = app.options.offscreen,
        .vanilla = app.options.vanilla,
        .initial_surface = app.options.ui_open,
    });
}

#if BOF3_FEATURE_CRASH_BACKUP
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
#endif

void BindVideoAudioFeatureCallbacks(Session& app)
{
#if BOF3_FEATURE_WIDESCREEN
    app.widescreen.BindApply(+[](int aspect_mode, int extra_cols)
                             {
                                 frontend::SetAspectMode(aspect_mode);
                                 frontend::SetWidescreenMode(
                                     extra_cols, extra_cols == CWidescreenFeature::kExtraColsAuto);
                             });
#endif
#if BOF3_FEATURE_VIDEO_FILTERS
    app.video_filters.BindApply(+[](const VideoFilterState& state)
                                {
                                    frontend::SetTextureFilter(state.texture_filter);
                                    frontend::SetTexturePolicy(state.texture_policy);
                                    frontend::SetOutputFilter(state.output_filter);
                                    frontend::SetPostAaMode(state.post_aa_mode);
                                    frontend::SetDisplayEffect(state.display_effect);
                                    frontend::SetPresentLinearFilter(state.linear_filter);
                                    frontend::SetAntiAliasMode(state.aa_mode);
                                    frontend::SetDitherMode(state.dither_mode);
                                    frontend::SetColor24Bit(state.color_24bit);
                                    frontend::SetChromaSmoothing(state.chroma_smooth);
                                });
#endif
#if BOF3_FEATURE_TEXTURE_SCALE
    app.texture_scale.BindApply(+[](int scale, int algo)
                                {
                                    frontend::SetTextureScaleAlgo(algo);
                                    frontend::SetTextureScale(scale);
                                });
#endif
#if BOF3_FEATURE_AUDIO_FILTERS
    app.audio_filters.BindApply(
        +[](void* user, bool low_pass, const std::string& device)
        {
            if (auto* audio = static_cast<AudioOut*>(user); audio != nullptr)
            {
                audio->SetLowPassEnabled(low_pass);
                audio->SetDeviceName(device);
            }
        },
        &app.live_audio);
#endif
    (void)app;
}

void BindFeatureCallbacks(Session& app)
{
#if BOF3_FEATURE_CHEATS || BOF3_FEATURE_FAST_STORY
    const machine::GameCheats* hooks =
        app.game != nullptr && !app.options.vanilla ? app.game->cheats : nullptr;
#endif
#if BOF3_FEATURE_CHEATS
    app.cheats.BindHooks(hooks);
#endif
#if BOF3_FEATURE_FAST_STORY
    app.fast_story.BindHooks(hooks);
#endif
    BindVideoAudioFeatureCallbacks(app);
#if BOF3_FEATURE_BATTLE_FAST_FORWARD || BOF3_FEATURE_AUTO_SAVE_AREA
    if (app.game != nullptr)
    {
#if BOF3_FEATURE_BATTLE_FAST_FORWARD
        app.battle_ff.ConfigurePrefixes(app.game->battle_image_prefix, app.game->boss_image_prefix);
#endif
#if BOF3_FEATURE_AUTO_SAVE_AREA
        app.auto_save_area.Configure(app.data_dir, app.game->area_image_prefix);
#endif
    }
#endif
}

void RegisterGameplayFeatures(Session& app)
{
#if BOF3_FEATURE_CHEATS
    app.features.Register(app.cheats);
#endif
#if BOF3_FEATURE_FAST_STORY
    app.features.Register(app.fast_story);
#endif
#if BOF3_FEATURE_REWIND
    app.features.Register(app.rewind);
#endif
#if BOF3_FEATURE_FAST_FORWARD
    app.features.Register(app.fast_forward);
#endif
#if BOF3_FEATURE_CRASH_BACKUP
    app.features.Register(app.crash_backup);
#endif
#if BOF3_FEATURE_BATTLE_FAST_FORWARD
    app.features.Register(app.battle_ff);
#endif
#if BOF3_FEATURE_SKIP_LOGO
    app.features.Register(app.logo_skip);
#endif
#if BOF3_FEATURE_AUTO_SAVE_AREA
    app.features.Register(app.auto_save_area);
#endif
    (void)app;
}

void RegisterDisplayAndToolFeatures(Session& app)
{
#if BOF3_FEATURE_HUD
    app.features.Register(app.hud);
#endif
#if BOF3_FEATURE_CRASH_RECORDER
    app.features.Register(app.flight);
#endif
#if BOF3_FEATURE_INPUT_DISPLAY
    app.features.Register(app.input_display);
#endif
    app.features.Register(app.digest_log);
#if BOF3_FEATURE_SCREENSHOT
    app.features.Register(app.screenshot);
#endif
#if BOF3_FEATURE_WIDESCREEN
    app.features.Register(app.widescreen);
#endif
#if BOF3_FEATURE_VIDEO_FILTERS
    app.features.Register(app.video_filters);
#endif
#if BOF3_FEATURE_TEXTURE_SCALE
    app.features.Register(app.texture_scale);
#endif
#if BOF3_FEATURE_AUDIO_FILTERS
    app.features.Register(app.audio_filters);
#endif
}

void RegisterAndEnableFeatures(Session& app)
{
    BindFeatureCallbacks(app);
    RegisterGameplayFeatures(app);
    RegisterDisplayAndToolFeatures(app);
#if BOF3_FEATURE_FAST_FORWARD
    if (!app.options.vanilla)
    {
        app.fast_forward.Enable();
    }
#endif
#if BOF3_FEATURE_SCREENSHOT
    if (!app.options.shots.empty() || app.options.vram_dump)
    {
        app.screenshot.Enable();
    }
#endif
    app.features.OnSettingsAll(app.settings, app.options.vanilla);
    bool need_disk_worker = false;
#if BOF3_FEATURE_CRASH_BACKUP
    need_disk_worker = need_disk_worker || app.crash_backup.IsEnabled();
#endif
#if BOF3_FEATURE_AUTO_SAVE_AREA
    need_disk_worker = need_disk_worker || app.auto_save_area.IsEnabled();
#endif
    if (need_disk_worker)
    {
        SharedDiskWorker().Start();
    }
#if BOF3_FEATURE_CRASH_BACKUP
    if (app.crash_backup.IsEnabled())
    {
        app.crash_backup.BeginSession(Windowed(app.options), app.options.vanilla);
        MaybePromptAndRestoreCrashBackup(app);
    }
#endif
}

#if BOF3_FEATURE_CRASH_RECORDER
[[noreturn]] void FinishOnHang(int status, const char* reason, void* user)
{
    if (auto* observer = static_cast<SessionObserver*>(user); observer != nullptr)
    {
        observer->Finish(status, reason);
    }
    std::fflush(nullptr);
    std::_Exit(status);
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
    return !app.data_dir.empty() ? (app.data_dir / "crashes") : std::filesystem::path("crashes");
}
#endif

#if BOF3_FEATURE_CRASH_BACKUP
std::filesystem::path ResolveBackupDir(const Session& app)
{
    if (!app.options.out_dir.empty())
    {
        return app.options.out_dir;
    }
    const auto exe_dir = ExecutableDir();
    return !exe_dir.empty() ? exe_dir : app.data_dir;
}
#endif

} // namespace

bool CAsyncCardStore::Write(int port, std::span<const std::uint8_t> data)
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
            core::Log::Warn("memcard", "failed to enqueue async write for \"{}\"", target.string());
            return false;
        }
        return true;
    }
    return m_disk.Write(port, data);
}

void CDigestLogFeature::Enable()
{
    if (m_path.empty())
    {
        return;
    }
    if (!m_logger)
    {
        m_logger = std::make_unique<frontend::DigestLogger>();
    }
    if (!m_logger->IsOpen() && !m_logger->Open(m_path))
    {
        m_logger.reset();
    }
}

void CDigestLogFeature::Disable()
{
    if (m_logger)
    {
        m_logger->Close();
        m_logger.reset();
    }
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

void InstallSDLLog()
{
    SDL_SetLogOutputFunction(ForwardSDLLog, nullptr);
}

bool LoadInputScript(Session& app)
{
    if (app.options.input_script.empty())
    {
        return true;
    }
    const auto bytes = core::ReadFileBytes(app.options.input_script);
    if (!bytes)
    {
        core::Log::Error("input", R"(cannot read the input script "{}")",
                         app.options.input_script.string());
        return false;
    }
    const std::string_view text(reinterpret_cast<const char*>(bytes->data()), bytes->size());
    InputScript script;
    std::string bad_word;
    if (!ParseInputScript(text, script, bad_word))
    {
        core::Log::Error("input", R"("{}": {})", app.options.input_script.string(), bad_word);
        return false;
    }
    app.script = std::move(script);
    return true;
}

std::unique_ptr<psx::IDiscSource> OpenDisc(Session& app, const std::filesystem::path& settings_dir)
{
    const machine::Game& game = *app.game;
    const std::filesystem::path exe_dir = ExecutableDir();
    const std::filesystem::path settings_path =
        ResolveConfigPath(app.options, settings_dir, game.config_name);
    app.settings = app.options.vanilla ? VanillaSettings() : ReadSettings(settings_path);
    app.launch_overrides.file = app.settings;
    std::string override_err;
    const bool overrides_ok = ApplyCliSettingOverrides(app.options, app.settings, &override_err);
    app.launch_overrides.launch = app.settings;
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

void StartFlightRecorder(Session& app, const psx::IDiscSource& disc)
{
    std::filesystem::path backup_path;
#if BOF3_FEATURE_CRASH_BACKUP
    app.crash_backup.Configure(ResolveBackupDir(app));
    backup_path = app.crash_backup.BackupPath();
#endif
#if BOF3_FEATURE_CRASH_RECORDER
    const std::filesystem::path disc_path = !disc.Cue().empty() ? disc.Cue() : app.options.disc;
    app.flight.Configure(CrashReporterConfig{
        .crash_root = ResolveCrashRoot(app),
        .executable = app.executable,
        .disc = disc_path,
        .record_input_out = app.options.record_input,
        .backup_state_path = backup_path,
        .hang_timeout_seconds = app.options.hang_timeout,
        .install_handlers = true,
        .capture_snapshots = !app.options.vanilla,
        .on_hang_exit = &FinishOnHang,
        .on_hang_exit_user = &app.observer,
    });
    app.flight.Enable();
#else
    (void)app;
    (void)disc;
    (void)backup_path;
#endif
}

bool CreateOrResetMachine(Session& app, psx::IDiscSource& disc, frontend::CSDL3Video& video)
{
#if BOF3_FEATURE_SKIP_LOGO
    app.logo_skip.BindMachine(nullptr);
#endif
    app.machine.reset();
    app.machine = machine::Machine::Create(disc, *app.game, video);
    if (!app.machine)
    {
        return false;
    }
    app.machine->SetOnImagesChanged(&OnSessionImagesChanged, &app);
    OnSessionImagesChanged(app.machine->Images(), &app);
#if BOF3_FEATURE_SKIP_LOGO
    app.logo_skip.BindMachine(app.machine.get());
#endif
    if (app.async_card_store.Active())
    {
        SharedDiskWorker().Flush();
        app.async_card_store.SetCardName(0, app.settings.memcard_slot1);
        app.async_card_store.SetCardName(1, app.settings.memcard_slot2);
        psx::SetMemCardStore(&app.async_card_store);
    }
    else
    {
        psx::ConfigureMemCards(app.save_dir);
    }
    app.vsyncs = 0;
    app.frame = 0;
    app.next_flight_snapshot_frame = 1;
    return true;
}

void ReportMissingBodies(const machine::OverlayRegistry& overlays, bool list)
{
    const auto missing = overlays.MissingBodies();
    if (missing.empty())
    {
        return;
    }
    std::size_t total = 0;
    for (const machine::ProgramImage& image : overlays.All())
    {
        total += image.functions.size();
    }
    core::Log::Print(list ? core::Log::Level::Info : core::Log::Level::Debug, "game",
                     "{} of {} game functions have no native body yet; --list-missing names them",
                     missing.size(), total);
    if (list)
    {
        for (const machine::ImageFunction* f : missing)
        {
            core::Log::Info("game", "no native body for \"{}\" at 0x{:08X}", f->name, f->address);
        }
    }
}

bool PrepareToRun(Session& app, psx::IDiscSource& disc, frontend::CSDL3Video& video)
{
#if BOF3_FEATURE_VIDEO_FILTERS
    frontend::RegisterPostFilters();
#endif
#if BOF3_FEATURE_TEXTURE_SCALE
    frontend::RegisterTextureUpscaler();
#endif
    ApplyRuntimeCliHints(app);
#if BOF3_FEATURE_VIDEO_FILTERS
    if (app.options.internal_res_given)
    {
        app.settings.internal_res = EffectiveInternalRes(app.options, app.settings);
    }
#endif
    frontend::SetHeadlessMode(!Windowed(app.options));
    ApplyRuntimeSettings(app.settings, Windowed(app.options) ? &app.live_audio : nullptr);
    app.live_audio.SetOutputMuted(app.options.headless || app.options.offscreen ||
                                  app.settings.mute_output);
    frontend::SetWindowTitle(std::string(app.game->title).c_str());
    if (app.options.headless || app.options.unthrottled || !app.options.dump_at.empty())
    {
        frontend::SetVsyncMode(frontend::kVsyncLimitless);
    }
    if (!frontend::InitHostPlatform())
    {
        return false;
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
    frontend::SetInternalResolution(EffectiveInternalRes(app.options, app.settings));
    UpdateFlightRuntimeSettings(app);
    return true;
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

std::string SetupFailureMessage(std::string_view config_name)
{
    const std::string_view init_err = frontend::LastHostInitError();
    if (!init_err.empty())
    {
        return std::string(init_err);
    }
    return std::format("The game could not set up its window or sound. Close other programs that "
                       "use them and start {} again.",
                       config_name);
}

void FatalSessionError(const Session& app, std::string_view sentence)
{
    core::Log::Error("game", "{}", sentence);
    if (Windowed(app.options))
    {
        ShowFatal(*app.game, sentence);
    }
}

void UpdateFlightRuntimeSettings(Session& app) noexcept
{
#if BOF3_FEATURE_CRASH_RECORDER
    CCrashReporter* reporter = app.flight.Reporter();
    if (reporter == nullptr)
    {
        return;
    }
#if BOF3_FEATURE_CHEATS
    const CheatSettings cheats = app.cheats.Settings();
#else
    const CheatSettings cheats{};
#endif
    reporter->SetRuntimeSettings(CrashRuntimeSettings{
        .internal_res = frontend::GetInternalResolution(),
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
#else
    (void)app;
#endif
}

} // namespace engine
