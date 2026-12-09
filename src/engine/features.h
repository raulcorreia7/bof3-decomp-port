#pragma once

#include "core/rewind.h"
#include "engine/crash.h"
#include "engine/metrics.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace engine
{

struct GameCheats;
struct Settings;
class IFileWorker;
class Machine;
class OverlayRegistry;

struct FeatureInputContext
{
    std::uint16_t* port1 = nullptr;
    std::int64_t frame = 0;
    bool windowed = false;
};

struct FeatureVBlankContext
{
    std::int64_t frame = 0;
    std::uint64_t vsync = 0U;
    bool presented = false;
    bool before_step = false;
};

class IFeature
{
public:
    virtual ~IFeature() = default;

    [[nodiscard]] virtual std::string_view Name() const noexcept = 0;

    [[nodiscard]] virtual bool VanillaDisabled() const noexcept { return true; }

    [[nodiscard]] virtual bool IsEnabled() const noexcept { return false; }

    virtual void Enable() {}

    virtual void Disable() {}

    virtual void OnInput(const FeatureInputContext& ctx) { (void)ctx; }

    virtual void OnVBlank(const FeatureVBlankContext& ctx) { (void)ctx; }

    virtual void OnDraw() {}

    virtual void OnSettings(const Settings& settings) { (void)settings; }

    [[nodiscard]] virtual std::size_t HeapBytes() const noexcept { return 0U; }
};

class CFeatureRegistry
{
public:
    void Register(IFeature& feature);

    void EnableAll(bool vanilla);

    void DisableAll();

    void OnInputAll(const FeatureInputContext& ctx);

    void OnVBlankAll(const FeatureVBlankContext& ctx);

    void OnDrawAll();

    void OnSettingsAll(const Settings& settings, bool vanilla);

    [[nodiscard]] IFeature* Find(std::string_view name) const noexcept;

    [[nodiscard]] std::size_t Size() const noexcept { return m_features.size(); }

    [[nodiscard]] std::size_t EnabledCount() const noexcept;

    [[nodiscard]] std::size_t TotalHeapBytes() const noexcept;

private:
    std::vector<IFeature*> m_features;
};

class CRewindFeature final : public IFeature
{
public:
    explicit CRewindFeature(core::RewindConfig config = {}) noexcept : m_config(config) {}

    [[nodiscard]] std::string_view Name() const noexcept override { return "rewind"; }

    [[nodiscard]] bool VanillaDisabled() const noexcept override { return true; }

    [[nodiscard]] bool IsEnabled() const noexcept override { return m_buffer != nullptr; }

    void Enable() override;

    void Disable() override;

    void OnSettings(const Settings& settings) override;

    [[nodiscard]] std::size_t HeapBytes() const noexcept override;

    [[nodiscard]] core::RewindBuffer* Buffer() noexcept { return m_buffer.get(); }

    [[nodiscard]] const core::RewindBuffer* Buffer() const noexcept { return m_buffer.get(); }

private:
    core::RewindConfig m_config{};
    std::unique_ptr<core::RewindBuffer> m_buffer;
};

class CCrashRecorderFeature final : public IFeature
{
public:
    void Configure(CrashReporterConfig config) { m_config = std::move(config); }

    [[nodiscard]] std::string_view Name() const noexcept override { return "crash_recorder"; }

    [[nodiscard]] bool VanillaDisabled() const noexcept override { return false; }

    [[nodiscard]] bool IsEnabled() const noexcept override { return m_reporter != nullptr; }

    void Enable() override;

    void Disable() override;

    [[nodiscard]] std::size_t HeapBytes() const noexcept override;

    [[nodiscard]] CCrashReporter* Reporter() noexcept { return m_reporter.get(); }

    [[nodiscard]] const CCrashReporter* Reporter() const noexcept { return m_reporter.get(); }

private:
    CrashReporterConfig m_config{};
    std::unique_ptr<CCrashReporter> m_reporter;
};

class CHudFeature final : public IFeature
{
public:
    [[nodiscard]] std::string_view Name() const noexcept override { return "hud"; }

    [[nodiscard]] bool VanillaDisabled() const noexcept override { return false; }

    [[nodiscard]] bool IsEnabled() const noexcept override { return m_metrics != nullptr; }

    void Enable() override;

    void Disable() override;

    void OnSettings(const Settings& settings) override;

    [[nodiscard]] std::size_t HeapBytes() const noexcept override;

    [[nodiscard]] MetricsTracker* Metrics() noexcept { return m_metrics.get(); }

    [[nodiscard]] const MetricsTracker* Metrics() const noexcept { return m_metrics.get(); }

private:
    std::unique_ptr<MetricsTracker> m_metrics;
};

class CFastForwardFeature final : public IFeature
{
public:
    CFastForwardFeature() noexcept;

    [[nodiscard]] std::string_view Name() const noexcept override { return "fast_forward"; }

    [[nodiscard]] bool VanillaDisabled() const noexcept override { return true; }

    [[nodiscard]] bool IsEnabled() const noexcept override { return m_enabled; }

    void Enable() override { m_enabled = true; }

    void Disable() override { m_enabled = false; }

    void OnSettings(const Settings& settings) override;

    [[nodiscard]] unsigned Speed() const noexcept { return m_speed; }

    [[nodiscard]] bool ToggleMode() const noexcept { return m_toggle; }

private:
    bool m_enabled = false;
    unsigned m_speed = 0U;
    bool m_toggle = false;
};

class CInputDisplayFeature final : public IFeature
{
public:
    [[nodiscard]] std::string_view Name() const noexcept override { return "input_display"; }

    [[nodiscard]] bool VanillaDisabled() const noexcept override { return true; }

    [[nodiscard]] bool IsEnabled() const noexcept override { return m_enabled; }

    void Enable() override { m_enabled = true; }

    void Disable() override { m_enabled = false; }

    void OnSettings(const Settings& settings) override;

private:
    bool m_enabled = false;
};

class CScreenshotFeature final : public IFeature
{
public:
    [[nodiscard]] std::string_view Name() const noexcept override { return "screenshot"; }

    [[nodiscard]] bool VanillaDisabled() const noexcept override { return false; }

    [[nodiscard]] bool IsEnabled() const noexcept override { return m_enabled; }

    void Enable() override { m_enabled = true; }

    void Disable() override { m_enabled = false; }

private:
    bool m_enabled = false;
};

class CWidescreenFeature final : public IFeature
{
public:
    [[nodiscard]] std::string_view Name() const noexcept override { return "widescreen"; }

    [[nodiscard]] bool VanillaDisabled() const noexcept override { return true; }

    [[nodiscard]] bool IsEnabled() const noexcept override { return m_aspect_mode != 0; }

    void Enable() override {}

    void Disable() override { m_aspect_mode = 0; }

    void OnSettings(const Settings& settings) override;

    [[nodiscard]] int AspectMode() const noexcept { return m_aspect_mode; }

private:
    int m_aspect_mode = 0;
};

class SnapshotFileWriter
{
public:
    [[nodiscard]] std::size_t HeapBytes() const noexcept;
    [[nodiscard]] std::vector<std::uint8_t>& ScratchBuffer();
    void DiscardScratch() noexcept;
    bool Commit(const std::filesystem::path& path, IFileWorker* worker,
                std::span<const std::uint8_t> bytes);
    bool CommitScratch(const std::filesystem::path& path, IFileWorker* worker);

private:
    std::unique_ptr<std::vector<std::uint8_t>> m_scratch;
};

class CCrashBackupFeature final : public IFeature
{
public:
    static constexpr std::uint64_t kVBlanksPerMinute = 3600U;
    static constexpr std::uint64_t kImageLoadSettleVBlanks = 210U;

    void Configure(std::filesystem::path dir);

    [[nodiscard]] std::string_view Name() const noexcept override { return "crash_backup"; }

    [[nodiscard]] bool VanillaDisabled() const noexcept override { return true; }

    [[nodiscard]] bool IsEnabled() const noexcept override { return m_enabled; }

    void Enable() override { m_enabled = m_interval_minutes > 0; }

    void Disable() override;

    void OnSettings(const Settings& settings) override;

    [[nodiscard]] std::size_t HeapBytes() const noexcept override;

    void BeginSession(bool windowed, bool vanilla);

    void EndSession();

    [[nodiscard]] bool HasPendingPrompt() const noexcept { return m_pending_prompt; }

    void ClearPendingPrompt() noexcept { m_pending_prompt = false; }

    [[nodiscard]] const std::filesystem::path& BackupPath() const noexcept { return m_backup_path; }

    [[nodiscard]] const std::filesystem::path& MarkerPath() const noexcept { return m_marker_path; }

    [[nodiscard]] bool ShouldCapture(std::uint64_t vsync, std::size_t image_count) noexcept;

    [[nodiscard]] std::vector<std::uint8_t>& ScratchBuffer() { return m_writer.ScratchBuffer(); }

    void DiscardScratch() noexcept { m_writer.DiscardScratch(); }

    [[nodiscard]] SnapshotFileWriter& Writer() noexcept { return m_writer; }

    bool CommitCapture(IFileWorker* worker, std::uint64_t vsync, std::size_t image_count);
    void RecordCapture(std::uint64_t vsync, std::size_t image_count) noexcept;

private:
    std::filesystem::path m_dir;
    std::filesystem::path m_backup_path;
    std::filesystem::path m_marker_path;
    SnapshotFileWriter m_writer;
    int m_interval_minutes = 5;
    std::uint64_t m_last_capture_vsync = 0U;
    std::uint64_t m_pending_image_vsync = 0U;
    std::size_t m_last_image_count = 0U;
    std::size_t m_seen_image_count = 0U;
    bool m_enabled = false;
    bool m_has_captured = false;
    bool m_pending_image_capture = false;
    bool m_pending_prompt = false;
};

class CFastStoryFeature final : public IFeature
{
public:
    explicit CFastStoryFeature(const GameCheats* hooks = nullptr) noexcept : m_hooks(hooks) {}

    [[nodiscard]] std::string_view Name() const noexcept override { return "fast_story"; }

    [[nodiscard]] bool VanillaDisabled() const noexcept override { return true; }

    [[nodiscard]] bool IsEnabled() const noexcept override { return m_enabled; }

    void BindHooks(const GameCheats* hooks) noexcept { m_hooks = hooks; }

    void Enable() override { m_enabled = true; }

    void Disable() override;

    void OnVBlank(const FeatureVBlankContext& ctx) override;

    void OnSettings(const Settings& settings) override;

private:
    const GameCheats* m_hooks = nullptr;
    bool m_enabled = false;
};

class CBattleFastForwardFeature final : public IFeature
{
public:
    void ConfigurePrefixes(std::string_view battle_prefix, std::string_view boss_prefix) noexcept;

    [[nodiscard]] std::string_view Name() const noexcept override { return "battle_fast_forward"; }

    [[nodiscard]] bool VanillaDisabled() const noexcept override { return true; }

    [[nodiscard]] bool IsEnabled() const noexcept override { return m_enabled; }

    void Enable() override { m_enabled = true; }

    void Disable() override;

    void OnSettings(const Settings& settings) override;

    void OnImagesChanged(const OverlayRegistry& registry);

    [[nodiscard]] bool IsBattleActive() const noexcept { return m_enabled && m_in_battle; }

    [[nodiscard]] unsigned ActiveSteps() const noexcept;

    [[nodiscard]] bool IsUncapped() const noexcept;

private:
    std::string_view m_battle_prefix;
    std::string_view m_boss_prefix;
    unsigned m_speed = 4U;
    bool m_enabled = false;
    bool m_in_battle = false;
};

class CLogoSkipFeature final : public IFeature
{
public:
    [[nodiscard]] std::string_view Name() const noexcept override { return "skip_logo"; }

    [[nodiscard]] bool VanillaDisabled() const noexcept override { return true; }

    [[nodiscard]] bool IsEnabled() const noexcept override { return m_enabled; }

    void BindMachine(Machine* machine) noexcept;

    void Enable() override;

    void Disable() override;

    void OnSettings(const Settings& settings) override;

private:
    Machine* m_machine = nullptr;
    bool m_enabled = false;
};

class CAutoSaveAreaFeature final : public IFeature
{
public:
    static constexpr std::uint64_t kAreaSettleVBlanks = 210U;

    void Configure(const std::filesystem::path& data_dir, std::string_view area_prefix);

    [[nodiscard]] std::string_view Name() const noexcept override { return "auto_save_area"; }

    [[nodiscard]] bool VanillaDisabled() const noexcept override { return true; }

    [[nodiscard]] bool IsEnabled() const noexcept override { return m_enabled; }

    void Enable() override { m_enabled = true; }

    void Disable() override;

    void OnSettings(const Settings& settings) override;

    [[nodiscard]] std::size_t HeapBytes() const noexcept override;

    void OnImagesChanged(const OverlayRegistry& registry);

    [[nodiscard]] const std::filesystem::path& SavePath() const noexcept { return m_save_path; }

    [[nodiscard]] bool ShouldCapture(std::uint64_t vsync) noexcept;

    [[nodiscard]] SnapshotFileWriter& Writer() noexcept { return m_writer; }

    void MarkCaptured() noexcept { m_pending_capture = false; }

private:
    std::filesystem::path m_save_path;
    std::string_view m_area_prefix;
    std::string m_active_area;
    SnapshotFileWriter m_writer;
    std::uint64_t m_settle_target_vsync = 0U;
    bool m_enabled = false;
    bool m_pending_capture = false;
};

}
