#include "psx/audio.h"
#include "psx/pad_bits.h"
#include "psx/snapshot.h"

#if BOF3_FEATURE_CRASH_BACKUP || BOF3_FEATURE_AUTO_SAVE_AREA
#include "core/arena.h"
#endif
#include "core/clock.h"
#include "core/fs.h"
#include "core/log.h"
#include "core/profile.h"
#if BOF3_FEATURE_CHEATS
#include "engine/cheats.h"
#endif
#if BOF3_FEATURE_CRASH_RECORDER
#include "engine/crash.h"
#endif
#include "engine/features.h"
#include "engine/keybindings.h"
#include "engine/metrics.h"
#include "engine/options.h"
#if BOF3_FEATURE_CRASH_BACKUP || BOF3_FEATURE_AUTO_SAVE_AREA
#include "engine/worker.h"
#endif
#include "frontend/digest_log.h"
#include "frontend/host.h"
#include "frontend/video_sdl3.h"
#include "machine/game.h"
#include "machine/machine.h"
#include "session.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace engine
{
namespace
{
constexpr unsigned kUncappedAudioDecimation = 4U;
constexpr std::uint64_t kPostBootRestoreVSync = 620U;

bool DumpVram(const Session& app, const VBlankAnchor& at)
{
    int width = 0;
    int height = 0;
    const std::string file = core::FormatAnchorPath(app.options.dump_path, at);
    if (frontend::SaveVramPpm(file, &width, &height))
    {
        core::Log::Info("video", "wrote the {}x{} px VRAM image to \"{}\"", width, height, file);
        return true;
    }
    core::Log::Error("video", "cannot write the VRAM image to \"{}\"", file);
    return false;
}

void DumpDueVram(Session& app, std::int64_t vblank)
{
    const std::vector<VBlankAnchor>& dumps = app.options.dump_at;
    app.dumped.resize(dumps.size(), false);
    for (std::size_t i = 0; i < dumps.size(); ++i)
    {
        const std::optional<std::int64_t> base = app.observer.EventVBlank(dumps[i].event);
        if (!app.dumped[i] && base && vblank >= *base + dumps[i].offset)
        {
            app.dumped[i] = true;
            app.dump_failed = !DumpVram(app, dumps[i]) || app.dump_failed;
        }
    }
    if (!dumps.empty() && std::ranges::all_of(app.dumped, [](bool done) { return done; }))
    {
        ShutdownSession(app, 0, "--dump-vram");
        std::_Exit(app.dump_failed ? 1 : 0);
    }
}

machine::Pads SoakInput(Session& app)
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

std::optional<std::int64_t> LookupObserverEventVBlank(std::string_view event, const void* user)
{
    const auto* observer = static_cast<const SessionObserver*>(user);
    return observer != nullptr ? observer->EventVBlank(event) : std::nullopt;
}

machine::Pads ScriptInput(const Session& app)
{
    const PartyPosFn pos_fn = (app.game != nullptr && app.game->cheats != nullptr)
                                  ? app.game->cheats->read_party_pos
                                  : nullptr;
    return {.port1 = SampleInputScript(app.script, app.vsyncs, &LookupObserverEventVBlank,
                                       &app.observer, pos_fn)};
}

machine::Pads ResolveScriptOrSoakPads(Session& app, const machine::Pads& fallback)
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

bool ReadyToRestoreStartSnapshot(const Session& app, const machine::Machine& machine)
{
    if (!app.load_snapshot_pending || !machine.CanSnapshot())
    {
        return false;
    }
    return app.load_snapshot_min_vsync == 0U ||
           (machine.Images().Installed().size() >= 2U && machine.VSync() >= kPostBootRestoreVSync);
}

void MaybeApplyStartSnapshotAndSimSetup(Session& app, machine::Machine& machine)
{
    if (ReadyToRestoreStartSnapshot(app, machine))
    {
        app.load_snapshot_pending = false;
        const auto bytes = core::ReadFileBytes(app.options.load_snapshot);
        if (!bytes || machine.Restore(*bytes) != psx::SnapshotError::Ok)
        {
            core::Log::Error("snapshot", R"(failed to restore snapshot "{}")",
                             app.options.load_snapshot.string());
            ShutdownSession(app, 1, "failed to restore snapshot");
            std::_Exit(1);
        }
        app.live_audio.ArmSmoothRamp();
    }
    if (!app.load_snapshot_pending && app.sim_setup_pending && machine.CanSnapshot())
    {
        app.sim_setup_pending = false;
        if (app.game->sim_setup == nullptr || !app.game->sim_setup->Apply())
        {
            core::Log::Error("sim", R"(failed to apply simulation setup "{}")",
                             app.options.sim_setup.string());
            ShutdownSession(app, 1, "failed to apply simulation setup");
            std::_Exit(1);
        }
    }
}

#if BOF3_FEATURE_CRASH_BACKUP || BOF3_FEATURE_AUTO_SAVE_AREA
bool CaptureMachineSnapshot(const machine::Machine& machine, SnapshotFileWriter& writer,
                            const std::filesystem::path& path, DiskWorker* worker)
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
#endif

void MaybeCaptureBackgroundSnapshots(Session& app, const machine::Machine& machine,
                                     const machine::VBlankStep& step)
{
    if (!step.presented || !machine.CanSnapshot())
    {
        return;
    }
#if BOF3_FEATURE_CRASH_RECORDER
    if (CCrashReporter* reporter = app.flight.Reporter();
        reporter != nullptr && reporter->CapturesSnapshots() &&
        step.frame >= app.next_flight_snapshot_frame)
    {
        if (machine.Snapshot(reporter->NextSnapshotBuffer()) == psx::SnapshotError::Ok)
        {
            reporter->PublishSnapshot(step.vsync, step.frame);
            app.next_flight_snapshot_frame = step.frame + kDefaultSnapshotIntervalFrames;
        }
    }
#endif
#if BOF3_FEATURE_CRASH_BACKUP
    const std::size_t img_count = machine.Images().Installed().size();
    if (app.crash_backup.ShouldCapture(step.vsync, img_count) &&
        CaptureMachineSnapshot(machine, app.crash_backup.Writer(), app.crash_backup.BackupPath(),
                               &SharedDiskWorker()))
    {
        app.crash_backup.RecordCapture(step.vsync, img_count);
    }
#endif
#if BOF3_FEATURE_AUTO_SAVE_AREA
    if (app.auto_save_area.ShouldCapture(step.vsync) &&
        CaptureMachineSnapshot(machine, app.auto_save_area.Writer(), app.auto_save_area.SavePath(),
                               &SharedDiskWorker()))
    {
        app.auto_save_area.MarkCaptured();
    }
#endif
    (void)app;
}

void ObserveVBlank(Session& app, const machine::Machine& machine, const machine::VBlankStep& step)
{
    const auto vblank = static_cast<std::int64_t>(step.vsync);
    app.spu_log.Advance();
    if (frontend::DigestLogger* digest = app.digest_log.Logger();
        digest != nullptr && digest->IsOpen())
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
#if BOF3_FEATURE_FAST_FORWARD
    if (app.options.vanilla || app.options.turbo < kMinFastForwardSpeed)
    {
        return 0U;
    }
    return std::min(app.options.turbo, kMaxFastForwardSpeed);
#else
    (void)app;
    return 0U;
#endif
}

machine::VBlankStep StepOneVBlank(Session& app, machine::Machine& machine,
                                  const machine::Pads& pads, unsigned audio_factor)
{
    UpdateFlightRuntimeSettings(app);
#if BOF3_FEATURE_CRASH_RECORDER
    CCrashReporter* reporter = app.flight.Reporter();
    if (reporter != nullptr)
    {
        reporter->RecordVBlank(machine.VSync(), pads.port1);
    }
#endif
    constexpr float kNsPerUs = 1000.0F;
    const auto step_t0 = std::chrono::steady_clock::now();
    const machine::VBlankStep step = machine.RunVBlank(pads);
    const auto step_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
                             std::chrono::steady_clock::now() - step_t0)
                             .count();
    app.live_audio.SetStepStats(static_cast<float>(step_ns) / kNsPerUs, psx::ActiveSpuVoices());
    if (step.running)
    {
        const std::span<const std::int16_t> pcm = machine.Audio();
        app.live_audio.PushVBlank(pcm, audio_factor);
        app.audio_out.Write(pcm);
        MaybeApplyStartSnapshotAndSimSetup(app, machine);
    }
#if BOF3_FEATURE_CRASH_RECORDER
    if (reporter != nullptr)
    {
        reporter->NoteFrame(step.frame);
    }
#endif
    if (step.running)
    {
        ObserveVBlank(app, machine, step);
        MaybeCaptureBackgroundSnapshots(app, machine, step);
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

unsigned FastForwardSpeed(const Session& app)
{
    const unsigned turbo = TurboSpeed(app);
    if (turbo != 0U)
    {
        return turbo;
    }
#if BOF3_FEATURE_BATTLE_FAST_FORWARD
    return std::max(app.overlay.FastForwardSteps(), app.battle_ff.ActiveSteps());
#else
    return app.overlay.FastForwardSteps();
#endif
}

bool IsFastForwardUncapped(const Session& app)
{
#if BOF3_FEATURE_BATTLE_FAST_FORWARD
    return app.overlay.IsUncappedFastForward() || app.battle_ff.IsUncapped();
#else
    return app.overlay.IsUncappedFastForward();
#endif
}

unsigned AudioDecimationFor(const Session& app, bool uncapped)
{
    const unsigned speed = FastForwardSpeed(app);
    return (uncapped && speed < kUncappedAudioDecimation) ? kUncappedAudioDecimation : speed;
}

FrameSample CaptureFrameSample(const Session& app, const frontend::PacedTickTiming& timing,
                               unsigned vblanks)
{
    const frontend::VideoStats vs = frontend::GetVideoStats();
    const psx::AudioStats as = app.live_audio.Stats();
    const auto gpu_ms = static_cast<float>(vs.draw_time_ms);
    return FrameSample{
        .total_ms = timing.total_ms,
        .sim_ms = timing.sim_ms,
        .input_step_ms = timing.input_step_ms,
        .gpu_ms = gpu_ms,
        .present_ms = std::max(0.0F, timing.present_wall_ms - gpu_ms),
        .pace_ms = timing.pace_ms,
        .audio_fill_ms = as.ring_fill_ms,
        .spu_pull_us = as.spu_pull_us,
        .vblanks = vblanks,
        .gpu_batches = vs.gpu_batches,
        .gpu_tris = vs.gpu_triangles,
        .gpu_hazards = vs.gpu_hazard_flushes,
    };
}

bool IsUncappedPacedMode(const Session& app)
{
    return app.options.unthrottled || IsFastForwardUncapped(app) ||
           app.settings.vsync_mode == frontend::kVsyncLimitless;
}

class IHost
{
public:
    IHost(frontend::CSDL3Video& video, bool is_pal, std::chrono::steady_clock::time_point started)
        : m_video(video), m_started(started), m_loop(is_pal)
    {
    }

    virtual ~IHost() = default;

    [[nodiscard]] virtual bool ShouldQuit() const { return frontend::QuitRequested(); }

    virtual bool HandlePaused(Session& /*app*/) { return false; }

    virtual unsigned PlanTicks(Session& app, bool& should_sleep) = 0;
    [[nodiscard]] virtual unsigned AudioDecimation() const = 0;
    virtual machine::Pads PollInput(Session& app) = 0;

    virtual void AfterStep(Session& /*app*/, machine::Machine& /*machine*/,
                           const machine::VBlankStep& /*step*/)
    {
    }

    virtual FrameSample Present(Session& app, unsigned vblanks,
                                const machine::VBlankStep& step) = 0;
    virtual void AfterTick(Session& app, const machine::VBlankStep& step, unsigned vblanks,
                           const FrameSample& sample) = 0;

protected:
    FrameSample PresentWithTiming(Session& app, unsigned vblanks, bool uncapped, bool presented)
    {
        const frontend::PacedTickTiming timing =
            m_loop.EndTick(m_video, m_plan, uncapped, presented);
        return CaptureFrameSample(app, timing, vblanks);
    }

    void LogReadyIfFirst(bool presented) { LogFirstFrame(m_first_frame, presented, m_started); }

    frontend::CSDL3Video& m_video;
    std::chrono::steady_clock::time_point m_started;
    frontend::PacedLoop m_loop;
    frontend::PacedPlan m_plan{};
    bool m_first_frame = true;
};

class CWindowHost final : public IHost
{
public:
    CWindowHost(frontend::CSDL3Video& video, bool is_pal,
                std::chrono::steady_clock::time_point started)
        : IHost(video, is_pal, started)
    {
    }

    ~CWindowHost() override
    {
        if (m_ff_vsync_overridden)
        {
            frontend::SetVsyncMode(m_saved_vsync_mode);
        }
    }

    [[nodiscard]] bool ShouldQuit() const override
    {
        frontend::PollHostEvents();
        return frontend::QuitRequested();
    }

    bool HandlePaused(Session& app) override
    {
        const bool paused = app.overlay.IsPaused();
#if BOF3_FEATURE_CRASH_RECORDER
        if (CCrashReporter* reporter = app.flight.Reporter(); reporter != nullptr)
        {
            reporter->SetPaused(paused);
        }
#endif
        m_loop.SetPaused(paused);
        if (!paused)
        {
            return false;
        }
        SyncFastForwardVsync(app, false);
        m_loop.ResetClock();
        m_latched_port1 = 0U;
        app.overlay.StepPaused();
        return true;
    }

    unsigned PlanTicks(Session& app, bool& should_sleep) override
    {
        frontend::PollHostEvents();
        m_router = app.input.PollRouter();
        const auto input_done = std::chrono::steady_clock::now();
        if (!app.options.vanilla)
        {
            app.overlay.PollFastForward(m_router);
        }
        m_uncapped_ff = IsUncappedPacedMode(app);
        m_audio_factor = AudioDecimationFor(app, m_uncapped_ff);
        SyncFastForwardVsync(app, true);
        m_plan = m_loop.BeginTick(FastForwardSpeed(app), m_uncapped_ff);
        m_plan.input_done = input_done;
        m_plan.input_polled = true;
        should_sleep = m_plan.slept;
        return m_plan.vblanks;
    }

    machine::Pads PollInput(Session& app) override
    {
        if (app.options.soak_seed != 0 || !app.options.input_script.empty())
        {
            return ResolveScriptOrSoakPads(app, machine::Pads{.port1 = m_router.game_pad});
        }
        m_latched_port1 = static_cast<std::uint16_t>(m_latched_port1 | m_router.game_pad);
        return machine::Pads{.port1 = m_latched_port1};
    }

    void AfterStep(Session& app, machine::Machine& machine,
                   const machine::VBlankStep& step) override
    {
        m_latched_port1 = step.presented ? 0U : m_latched_port1;
        if (m_suspend_restore_pending && machine.CanSnapshot())
        {
            m_suspend_restore_pending = !TryRestoreSuspendState(app, machine);
        }
    }

    FrameSample Present(Session& app, unsigned vblanks, const machine::VBlankStep& step) override
    {
        const FrameSample sample = PresentWithTiming(app, vblanks, m_uncapped_ff, step.presented);
        BOF3_FRAME_MARK();
        return sample;
    }

    void AfterTick(Session& app, const machine::VBlankStep& step, unsigned vblanks,
                   const FrameSample& sample) override
    {
        if (vblanks > 0U)
        {
            app.vsyncs = static_cast<std::int64_t>(step.vsync);
            app.frame = step.frame;
            app.observer.OnTick(sample, step.presented);
            LogReadyIfFirst(step.presented);
        }
        app.overlay.AfterVBlank(m_router, true, sample);
    }

    [[nodiscard]] unsigned AudioDecimation() const override { return m_audio_factor; }

private:
    void SyncFastForwardVsync(const Session& app, bool allow_override)
    {
        const bool want = allow_override && IsFastForwardUncapped(app);
        if (want == m_ff_vsync_overridden)
        {
            return;
        }
        m_ff_vsync_overridden = want;
        if (want)
        {
            m_saved_vsync_mode = app.settings.vsync_mode;
            frontend::SetVsyncMode(frontend::kVsyncLimitless);
        }
        else
        {
            frontend::SetVsyncMode(allow_override ? app.settings.vsync_mode : m_saved_vsync_mode);
        }
    }

    RouterOutput m_router{};
    std::uint16_t m_latched_port1 = 0U;
    bool m_suspend_restore_pending = true;
    bool m_ff_vsync_overridden = false;
    bool m_uncapped_ff = false;
    unsigned m_audio_factor = 1U;
    int m_saved_vsync_mode = frontend::kVsyncOff;
};

class CHeadlessHost final : public IHost
{
public:
    CHeadlessHost(frontend::CSDL3Video& video, std::chrono::steady_clock::time_point started)
        : IHost(video, false, started)
    {
    }

    unsigned PlanTicks(Session& app, bool& should_sleep) override
    {
        should_sleep = false;
        m_turbo = std::max(1U, TurboSpeed(app));
        m_plan = {.vblanks = m_turbo, .sim_start = std::chrono::steady_clock::now()};
        return m_turbo;
    }

    [[nodiscard]] unsigned AudioDecimation() const override { return m_turbo; }

    machine::Pads PollInput(Session& app) override
    {
        return app.vsyncs == 0 ? m_pads : ResolveScriptOrSoakPads(app, m_pads);
    }

    FrameSample Present(Session& app, unsigned vblanks,
                        const machine::VBlankStep& /*step*/) override
    {
        return PresentWithTiming(app, vblanks, true, true);
    }

    void AfterTick(Session& app, const machine::VBlankStep& step, unsigned /*vblanks*/,
                   const FrameSample& sample) override
    {
        app.vsyncs = static_cast<std::int64_t>(step.vsync);
        app.frame = step.frame;
        const RouterOutput router = app.input.PollRouter();
        app.overlay.AfterVBlank(router, step.presented, sample);
        app.observer.OnTick(sample, step.presented);
        m_pads = ResolveScriptOrSoakPads(app, machine::Pads{.port1 = router.game_pad});
        LogReadyIfFirst(step.presented);
    }

private:
    machine::Pads m_pads{};
    unsigned m_turbo = 1U;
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
#if BOF3_FEATURE_CHEATS
            m_turbo_confirm.Reset();
#endif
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
        machine::VBlankStep step{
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
    bool StepVBlanks(unsigned vblanks, machine::VBlankStep& step)
    {
        bool any_presented = false;
        const unsigned audio_factor = m_host.AudioDecimation();
        for (unsigned s = 0; s < vblanks; ++s)
        {
            machine::Pads step_pads = m_host.PollInput(m_app);
#if BOF3_FEATURE_CHEATS
            step_pads.port1 = m_turbo_confirm.Apply(
                step_pads.port1, Windowed(m_app.options) && m_app.settings.turbo_confirm,
                m_app.frame, psx::PadBit::kCross);
#endif
            m_app.features.OnVBlankAll(FeatureVBlankContext{
                .frame = m_app.frame,
                .vsync = static_cast<std::uint64_t>(m_app.vsyncs),
                .presented = false,
                .before_step = true,
            });
            step = StepOneVBlank(m_app, *m_app.machine, step_pads, audio_factor);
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
#if BOF3_FEATURE_CHEATS
    TurboConfirm m_turbo_confirm{};
#endif
};

} // namespace

void RunGameLoop(Session& app, frontend::CSDL3Video& video,
                 std::chrono::steady_clock::time_point started)
{
    if (Windowed(app.options))
    {
        CWindowHost host(video, app.game->is_pal, started);
        CApp(app, host).Run();
    }
    else
    {
        CHeadlessHost host(video, started);
        CApp(app, host).Run();
    }
}

} // namespace engine
