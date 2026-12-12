#pragma once

#include "psx/memcard.h"

#include "audio_out.h"
#if BOF3_FEATURE_CHEATS
#include "engine/cheats.h"
#endif
#include "engine/features.h"
#include "engine/input_sdl.h"
#include "engine/keybindings.h"
#include "engine/options.h"
#include "engine/overlay.h"
#include "engine/worker.h"
#include "frontend/digest_log.h"
#include "machine/game.h"
#include "machine/machine.h"
#include "observe.h"
#include "spu_log.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace frontend
{
class CSDL3Video;
}

namespace psx
{
class IDiscSource;
}

namespace engine
{

class CAsyncCardStore final : public psx::ICardStore
{
public:
    void Configure(std::filesystem::path save_dir, DiskWorker* worker)
    {
        m_disk.SetSaveDir(std::move(save_dir));
        m_worker = worker;
    }

    void SetCardName(int port, std::string_view name) { m_disk.SetCardName(port, name); }

    [[nodiscard]] const std::string& CardName(int port) const noexcept
    {
        return m_disk.CardName(port);
    }

    [[nodiscard]] bool Active() const { return m_disk.Active(); }

    void EnsureReady() override { m_disk.EnsureReady(); }

    [[nodiscard]] psx::CardReadStatus Read(int port, std::vector<std::uint8_t>& out) override
    {
        if (m_worker != nullptr)
        {
            m_worker->Flush();
        }
        return m_disk.Read(port, out);
    }

    bool Write(int port, std::span<const std::uint8_t> data) override;

private:
    psx::CDiskCardStore m_disk;
    DiskWorker* m_worker = nullptr;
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

    void Enable() override;
    void Disable() override;

    [[nodiscard]] std::size_t HeapBytes() const noexcept override
    {
        return m_logger ? sizeof(frontend::DigestLogger) : 0U;
    }

    [[nodiscard]] frontend::DigestLogger* Logger() noexcept { return m_logger.get(); }

private:
    std::filesystem::path m_path;
    std::unique_ptr<frontend::DigestLogger> m_logger;
};

struct Session
{
    AudioOut live_audio;
    const machine::Game* game = nullptr;
    std::unique_ptr<machine::Machine> machine;
    std::int64_t frame = 0;
    std::int64_t vsyncs = 0;
    std::int64_t next_flight_snapshot_frame = 1;
    std::uint64_t load_snapshot_min_vsync = 0U;
    bool suspend_restore_failed = false;
    OverlayController overlay;
    SpuLogger spu_log;
#if BOF3_FEATURE_HUD
    CHudFeature hud;
#endif
#if BOF3_FEATURE_INPUT_DISPLAY
    CInputDisplayFeature input_display;
#endif
#if BOF3_FEATURE_SCREENSHOT
    CScreenshotFeature screenshot;
#endif
#if BOF3_FEATURE_WIDESCREEN
    CWidescreenFeature widescreen;
#endif
#if BOF3_FEATURE_VIDEO_FILTERS
    CVideoFiltersFeature video_filters;
#endif
#if BOF3_FEATURE_TEXTURE_SCALE
    CTextureScaleFeature texture_scale;
#endif
#if BOF3_FEATURE_AUDIO_FILTERS
    CAudioFiltersFeature audio_filters;
#endif
    AudioRecorder audio_out;
    CFeatureRegistry features;
#if BOF3_FEATURE_FAST_FORWARD
    CFastForwardFeature fast_forward;
#endif
#if BOF3_FEATURE_REWIND
    CRewindFeature rewind;
#endif
    std::filesystem::path executable;
    std::filesystem::path settings_file;
    std::filesystem::path save_dir;
    std::filesystem::path data_dir;
    std::vector<bool> dumped;
#if BOF3_FEATURE_CHEATS
    CCheats cheats;
#endif
#if BOF3_FEATURE_FAST_STORY
    CFastStoryFeature fast_story;
#endif
    CDigestLogFeature digest_log;
    CAsyncCardStore async_card_store;
    InputScript script;
#if BOF3_FEATURE_CRASH_BACKUP
    CCrashBackupFeature crash_backup;
#endif
#if BOF3_FEATURE_BATTLE_FAST_FORWARD
    CBattleFastForwardFeature battle_ff;
#endif
#if BOF3_FEATURE_SKIP_LOGO
    CLogoSkipFeature logo_skip;
#endif
#if BOF3_FEATURE_AUTO_SAVE_AREA
    CAutoSaveAreaFeature auto_save_area;
#endif
    Settings settings;
    LaunchOverrides launch_overrides;
#if BOF3_FEATURE_CRASH_RECORDER
    CCrashRecorderFeature flight;
#endif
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

[[nodiscard]] bool Windowed(const Options& options);
void InstallSDLLog();
[[nodiscard]] bool LoadInputScript(Session& app);
[[nodiscard]] std::unique_ptr<psx::IDiscSource> OpenDisc(Session& app,
                                                         const std::filesystem::path& settings_dir);
void StartFlightRecorder(Session& app, const psx::IDiscSource& disc);
[[nodiscard]] bool CreateOrResetMachine(Session& app, psx::IDiscSource& disc,
                                        frontend::CSDL3Video& video);
void ReportMissingBodies(const machine::OverlayRegistry& overlays, bool list);
[[nodiscard]] bool PrepareToRun(Session& app, psx::IDiscSource& disc, frontend::CSDL3Video& video);
[[nodiscard]] bool PrepareInitialSimOptions(Session& app);
[[nodiscard]] std::string SetupFailureMessage(std::string_view config_name);
void FatalSessionError(const Session& app, std::string_view sentence);
void UpdateFlightRuntimeSettings(Session& app) noexcept;

void RunGameLoop(Session& app, frontend::CSDL3Video& video,
                 std::chrono::steady_clock::time_point started);

[[nodiscard]] bool TryRestoreSuspendState(Session& app, machine::Machine& machine);
void TrySaveSuspendState(const Session& app, const machine::Machine& machine);
void TryWriteSaveSnapshot(const Session& app, int status);
void ShutdownSession(Session& app, int status, const char* why);

} // namespace engine
