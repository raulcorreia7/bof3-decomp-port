#include "engine/run.h"

#include "psx/memcard.h"
#include "psx/psyq_ext.h"
#include "psx/snapshot.h"

#include "core/fs.h"
#include "core/log.h"
#include "engine/build_info.h"
#if BOF3_FEATURE_CRASH_RECORDER
#include "engine/crash.h"
#endif
#include "engine/doctor.h"
#include "engine/options.h"
#include "engine/overlay.h"
#include "engine/save_cli.h"
#include "engine/saves.h"
#include "engine/worker.h"
#include "frontend/host.h"
#include "frontend/video_sdl3.h"
#include "machine/game.h"
#include "machine/machine.h"
#include "session.h"

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <format>
#include <memory>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace engine
{
namespace
{
constexpr int kUsageExitCode = 2;

bool CaptureAndWriteSnapshot(const machine::Machine& machine, const std::filesystem::path& path,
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

#if BOF3_FEATURE_CRASH_RECORDER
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
#endif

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
    frontend::CSDL3Video& video = frontend::DefaultVideo();
    if (!CreateOrResetMachine(app, *disc, video))
    {
        FatalSessionError(
            app, std::format("The game could not start. Start {} again; if it keeps failing, check "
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
        FatalSessionError(app, SetupFailureMessage(app.game->config_name));
        return 1;
    }
    if (!PrepareInitialSimOptions(app))
    {
        app.machine.reset();
        return kUsageExitCode;
    }
    RunGameLoop(app, video, started);
    if (app.machine)
    {
        TrySaveSuspendState(app, *app.machine);
    }
    ShutdownSession(app, 0, "the game returned");
    return 0;
}

} // namespace

bool TryRestoreSuspendState(Session& app, machine::Machine& machine)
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
    const auto status = InspectSuspendState(path);
    if (status != SuspendStateStatus::Present)
    {
        app.suspend_restore_failed = status == SuspendStateStatus::Failed;
        return true;
    }
    std::string err;
    const auto bytes = core::ReadFileBytes(path, &err);
    if (bytes)
    {
        const auto result = machine.Restore(*bytes);
        if (result == psx::SnapshotError::Ok)
        {
            app.live_audio.ArmSmoothRamp();
            core::Log::Info("state", "resumed suspend state from \"{}\"", path.string());
            if (!DeleteSaveSlotFile(path))
            {
                core::Log::Warn("state", "could not remove consumed suspend state \"{}\"",
                                path.string());
            }
            return true;
        }
        err = std::string(psx::SnapshotErrorString(result));
    }
    // Never delete or overwrite a state that failed to restore.
    app.suspend_restore_failed = true;
    core::Log::Error("state", "preserved failed suspend state \"{}\": {}", path.string(), err);
    return true;
}

void TrySaveSuspendState(const Session& app, const machine::Machine& machine)
{
    if (!Windowed(app.options) || !app.settings.suspend_on_quit || app.suspend_restore_failed)
    {
        return;
    }
    const std::filesystem::path path = SuspendStatePath(app.data_dir);
    // Suspend can be enabled after the one-time restore check, or quit can precede it.
    const auto status = InspectSuspendState(path);
    if (status == SuspendStateStatus::Present)
    {
        core::Log::Warn("state", "preserved existing suspend state \"{}\"", path.string());
        return;
    }
    if (status == SuspendStateStatus::Failed)
    {
        return;
    }
    std::string error;
    if (CaptureAndWriteSnapshot(machine, path, &error))
    {
        core::Log::Info("state", "saved suspend state to \"{}\"", path.string());
    }
    else
    {
        core::Log::Warn("state", "could not save suspend state \"{}\": {}", path.string(), error);
    }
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

void ShutdownSession(Session& app, int status, const char* why)
{
    TryWriteSaveSnapshot(app, status);
#if BOF3_FEATURE_CRASH_BACKUP
    if (status == 0)
    {
        app.crash_backup.EndSession();
    }
#endif
    psx::ReportStubs();
    app.observer.WriteReport(status, why);
#if BOF3_FEATURE_SKIP_LOGO
    app.logo_skip.BindMachine(nullptr);
#endif
    app.features.DisableAll();
    app.overlay.Close();
    app.machine.reset();
    app.input.Close();
    psx::SetMemCardStore(nullptr);
    SharedDiskWorker().Shutdown();
    app.live_audio.Close();
    app.audio_out.Close();
    app.spu_log.Close();
    app.digest_log.Disable();
    frontend::ShutdownPlatform();
    core::Log::Close();
    std::fflush(nullptr);
}

int Run(int argc, char** argv, const machine::Game& game)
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
        const std::string ver = std::format("{} {} ({} {})\n", game.config_name, build.version,
                                            build.git_commit, build.build_type);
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
        return RunSaveCli(app->options, game.save_codec);
    }
#if BOF3_FEATURE_CRASH_RECORDER
    if (!app->options.decode_crash.empty())
    {
        return RunDecodeCrashCli(app->options.decode_crash);
    }
#endif
    if (app->options.doctor)
    {
        return RunDoctor(app->options, game);
    }
    app->soak_state = static_cast<std::uint32_t>(app->options.soak_seed);
    if (!LoadInputScript(*app))
    {
        return kUsageExitCode;
    }
    InstallSDLLog();
    app->observer.Start(app->options, game.overlays, &app->audio_out, nullptr);
    return RunSession(*app, started);
}

} // namespace engine
