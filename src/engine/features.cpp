#include "engine/features.h"

#include "core/fs.h"
#include "core/rewind.h"
#include "engine/cheats.h"
#include "engine/crash.h"
#include "engine/metrics.h"
#include "engine/options.h"
#include "engine/saves.h"
#include "engine/worker.h"
#include "machine/images.h"
#include "machine/machine.h"
#include "machine/overlay_registry.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace engine
{

void CFeatureRegistry::Register(IFeature& feature)
{
    if (std::ranges::find(m_features, &feature) == m_features.end())
    {
        m_features.push_back(&feature);
    }
}

void CFeatureRegistry::EnableAll(bool vanilla)
{
    for (IFeature* feature : m_features)
    {
        if (vanilla && feature->VanillaDisabled())
        {
            feature->Disable();
            continue;
        }
        feature->Enable();
    }
}

void CFeatureRegistry::DisableAll()
{
    for (IFeature* feature : std::views::reverse(m_features))
    {
        feature->Disable();
    }
}

void CFeatureRegistry::OnInputAll(const FeatureInputContext& ctx)
{
    for (IFeature* feature : m_features)
    {
        if (feature->IsEnabled())
        {
            feature->OnInput(ctx);
        }
    }
}

void CFeatureRegistry::OnVBlankAll(const FeatureVBlankContext& ctx)
{
    for (IFeature* feature : m_features)
    {
        if (feature->IsEnabled())
        {
            feature->OnVBlank(ctx);
        }
    }
}

void CFeatureRegistry::OnDrawAll()
{
    for (IFeature* feature : m_features)
    {
        if (feature->IsEnabled())
        {
            feature->OnDraw();
        }
    }
}

void CFeatureRegistry::OnSettingsAll(const Settings& settings, bool vanilla)
{
    for (IFeature* feature : m_features)
    {
        if (vanilla && feature->VanillaDisabled())
        {
            feature->Disable();
            continue;
        }
        feature->OnSettings(settings);
    }
}

IFeature* CFeatureRegistry::Find(std::string_view name) const noexcept
{
    for (IFeature* feature : m_features)
    {
        if (feature->Name() == name)
        {
            return feature;
        }
    }
    return nullptr;
}

std::size_t CFeatureRegistry::EnabledCount() const noexcept
{
    std::size_t count = 0U;
    for (const IFeature* feature : m_features)
    {
        if (feature->IsEnabled())
        {
            ++count;
        }
    }
    return count;
}

std::size_t CFeatureRegistry::TotalHeapBytes() const noexcept
{
    std::size_t total = 0U;
    for (const IFeature* feature : m_features)
    {
        total += feature->HeapBytes();
    }
    return total;
}

void CRewindFeature::Enable()
{
    if (!m_buffer)
    {
        m_buffer = std::make_unique<core::RewindBuffer>(m_config);
    }
}

void CRewindFeature::Disable()
{
    m_buffer.reset();
}

void CRewindFeature::OnSettings(const Settings& settings)
{
    if (settings.rewind_enabled)
    {
        Enable();
    }
    else
    {
        Disable();
    }
}

std::size_t CRewindFeature::HeapBytes() const noexcept
{
    if (!m_buffer)
    {
        return 0U;
    }
    return sizeof(core::RewindBuffer) + m_buffer->MemoryBytes();
}

void CCrashRecorderFeature::Enable()
{
    if (!m_reporter)
    {
        m_reporter = std::make_unique<CCrashReporter>();
        m_reporter->Start(m_config);
    }
}

void CCrashRecorderFeature::Disable()
{
    if (m_reporter)
    {
        m_reporter->Stop();
        m_reporter.reset();
    }
}

std::size_t CCrashRecorderFeature::HeapBytes() const noexcept
{
    return m_reporter ? sizeof(CCrashReporter) : 0U;
}

void CHudFeature::Enable()
{
    if (!m_metrics)
    {
        m_metrics = std::make_unique<MetricsTracker>();
    }
}

void CHudFeature::Disable()
{
    m_metrics.reset();
}

void CHudFeature::OnSettings(const Settings& settings)
{
    if (settings.metrics_hud_mode > 0 || settings.show_fps)
    {
        Enable();
    }
    else
    {
        Disable();
    }
}

std::size_t CHudFeature::HeapBytes() const noexcept
{
    return m_metrics ? sizeof(MetricsTracker) : 0U;
}

CFastForwardFeature::CFastForwardFeature() noexcept : m_speed(kDefaultFastForwardSpeed) {}

void CFastForwardFeature::OnSettings(const Settings& settings)
{
    m_speed = settings.fast_forward_speed;
    m_toggle = settings.fast_forward_toggle;
}

void CInputDisplayFeature::OnSettings(const Settings& settings)
{
    if (settings.input_display)
    {
        Enable();
    }
    else
    {
        Disable();
    }
}

void CWidescreenFeature::OnSettings(const Settings& settings)
{
    m_aspect_mode = settings.aspect_mode;
}

std::size_t SnapshotFileWriter::HeapBytes() const noexcept
{
    if (!m_scratch)
    {
        return 0U;
    }
    return sizeof(std::vector<std::uint8_t>) + m_scratch->capacity();
}

std::vector<std::uint8_t>& SnapshotFileWriter::ScratchBuffer()
{
    if (!m_scratch)
    {
        m_scratch = std::make_unique<std::vector<std::uint8_t>>();
    }
    return *m_scratch;
}

void SnapshotFileWriter::DiscardScratch() noexcept
{
    if (m_scratch)
    {
        std::vector<std::uint8_t>().swap(*m_scratch);
        m_scratch.reset();
    }
}

bool SnapshotFileWriter::Commit(const std::filesystem::path& path, IFileWorker* worker,
                                std::span<const std::uint8_t> bytes)
{
    auto& buf = ScratchBuffer();
    buf.assign(bytes.begin(), bytes.end());
    return CommitScratch(path, worker);
}

bool SnapshotFileWriter::CommitScratch(const std::filesystem::path& path, IFileWorker* worker)
{
    if (!m_scratch || m_scratch->empty() || path.empty())
    {
        return false;
    }
    const bool ok = (worker != nullptr) ? worker->EnqueueAtomicWrite(path, std::move(*m_scratch))
                                        : core::WriteFileAtomic(path, *m_scratch);
    DiscardScratch();
    return ok;
}

void CCrashBackupFeature::Configure(std::filesystem::path dir)
{
    m_dir = std::move(dir);
    m_backup_path = m_dir.empty() ? std::filesystem::path{} : (m_dir / "crash_backup.b3s");
    m_marker_path = m_dir.empty() ? std::filesystem::path{} : (m_dir / "crash_backup.running");
}

void CCrashBackupFeature::Disable()
{
    m_enabled = false;
    m_pending_prompt = false;
    m_writer.DiscardScratch();
}

void CCrashBackupFeature::OnSettings(const Settings& settings)
{
    m_interval_minutes = std::max(0, settings.crash_backup_minutes);
    if (m_interval_minutes > 0)
    {
        m_enabled = true;
    }
    else
    {
        Disable();
    }
}

std::size_t CCrashBackupFeature::HeapBytes() const noexcept
{
    return m_writer.HeapBytes();
}

void CCrashBackupFeature::BeginSession(bool windowed, bool vanilla)
{
    m_pending_prompt = false;
    if (vanilla || !m_enabled || m_marker_path.empty())
    {
        return;
    }
    std::error_code ec;
    const bool had_marker = std::filesystem::exists(m_marker_path, ec);
    const bool has_backup = !m_backup_path.empty() && std::filesystem::exists(m_backup_path, ec);
    if (windowed && had_marker && has_backup)
    {
        m_pending_prompt = true;
    }
    constexpr std::uint8_t kMarkerByte = 1U;
    const std::span<const std::uint8_t> marker(&kMarkerByte, 1U);
    (void)core::WriteFileAtomic(m_marker_path, marker);
}

void CCrashBackupFeature::EndSession()
{
    if (m_marker_path.empty())
    {
        return;
    }
    std::error_code ec;
    std::filesystem::remove(m_marker_path, ec);
}

bool CCrashBackupFeature::ShouldCapture(std::uint64_t vsync, std::size_t image_count) noexcept
{
    if (!m_enabled || m_interval_minutes <= 0 || m_backup_path.empty())
    {
        return false;
    }
    if (image_count != m_seen_image_count)
    {
        m_seen_image_count = image_count;
        m_pending_image_capture = true;
        m_pending_image_vsync = vsync + kImageLoadSettleVBlanks;
    }
    if (m_pending_image_capture)
    {
        return vsync >= m_pending_image_vsync;
    }
    if (!m_has_captured)
    {
        return vsync >= kImageLoadSettleVBlanks;
    }
    const std::uint64_t interval_vblanks =
        static_cast<std::uint64_t>(m_interval_minutes) * kVBlanksPerMinute;
    return vsync >= m_last_capture_vsync + interval_vblanks;
}

bool CCrashBackupFeature::CommitCapture(IFileWorker* worker, std::uint64_t vsync,
                                        std::size_t image_count)
{
    if (!m_enabled || !m_writer.CommitScratch(m_backup_path, worker))
    {
        return false;
    }
    RecordCapture(vsync, image_count);
    return true;
}

void CCrashBackupFeature::RecordCapture(std::uint64_t vsync, std::size_t image_count) noexcept
{
    m_has_captured = true;
    m_pending_image_capture = false;
    m_last_capture_vsync = vsync;
    m_last_image_count = image_count;
    m_seen_image_count = image_count;
}

void CFastStoryFeature::Disable()
{
    const bool was_enabled = m_enabled;
    m_enabled = false;
    if (was_enabled && m_hooks != nullptr && m_hooks->apply_fast_story != nullptr)
    {
        m_hooks->apply_fast_story(false);
    }
}

void CFastStoryFeature::OnVBlank(const FeatureVBlankContext& ctx)
{
    if (!m_enabled || !ctx.before_step || m_hooks == nullptr ||
        m_hooks->apply_fast_story == nullptr)
    {
        return;
    }
    m_hooks->apply_fast_story(true);
}

void CFastStoryFeature::OnSettings(const Settings& settings)
{
    if (settings.fast_story)
    {
        Enable();
    }
    else
    {
        Disable();
    }
}

void CBattleFastForwardFeature::ConfigurePrefixes(std::string_view battle_prefix,
                                                  std::string_view boss_prefix) noexcept
{
    m_battle_prefix = battle_prefix;
    m_boss_prefix = boss_prefix;
}

void CBattleFastForwardFeature::Disable()
{
    m_enabled = false;
    m_in_battle = false;
}

void CBattleFastForwardFeature::OnSettings(const Settings& settings)
{
    m_speed = settings.fast_forward_speed;
    if (settings.battle_fast_forward)
    {
        Enable();
    }
    else
    {
        Disable();
    }
}

void CBattleFastForwardFeature::OnImagesChanged(const OverlayRegistry& registry)
{
    if (!m_enabled)
    {
        m_in_battle = false;
        return;
    }
    bool found = false;
    for (const ProgramImage* img : registry.Installed())
    {
        if (img == nullptr || img->name == nullptr)
        {
            continue;
        }
        const std::string_view name(img->name);
        if ((!m_battle_prefix.empty() && name.starts_with(m_battle_prefix)) ||
            (!m_boss_prefix.empty() && name.starts_with(m_boss_prefix)))
        {
            found = true;
            break;
        }
    }
    m_in_battle = found;
}

unsigned CBattleFastForwardFeature::ActiveSteps() const noexcept
{
    if (!IsBattleActive())
    {
        return 0U;
    }
    if (m_speed == kUncappedFastForwardSpeed)
    {
        return kMaxFastForwardSpeed;
    }
    return std::clamp(m_speed, kMinFastForwardSpeed, kMaxFastForwardSpeed);
}

bool CBattleFastForwardFeature::IsUncapped() const noexcept
{
    return IsBattleActive() && m_speed == kUncappedFastForwardSpeed;
}

void CLogoSkipFeature::BindMachine(Machine* machine) noexcept
{
    m_machine = machine;
    if (m_machine != nullptr)
    {
        m_machine->SetSkipLogo(m_enabled);
    }
}

void CLogoSkipFeature::Enable()
{
    m_enabled = true;
    if (m_machine != nullptr)
    {
        m_machine->SetSkipLogo(true);
    }
}

void CLogoSkipFeature::Disable()
{
    m_enabled = false;
    if (m_machine != nullptr)
    {
        m_machine->SetSkipLogo(false);
    }
}

void CLogoSkipFeature::OnSettings(const Settings& settings)
{
    if (settings.skip_logo)
    {
        Enable();
    }
    else
    {
        Disable();
    }
}

void CAutoSaveAreaFeature::Configure(const std::filesystem::path& data_dir,
                                     std::string_view area_prefix)
{
    m_save_path = AutoSaveStatePath(data_dir);
    m_area_prefix = area_prefix;
}

void CAutoSaveAreaFeature::Disable()
{
    m_enabled = false;
    m_pending_capture = false;
    m_active_area.clear();
    m_settle_target_vsync = 0U;
    m_writer.DiscardScratch();
}

void CAutoSaveAreaFeature::OnSettings(const Settings& settings)
{
    if (settings.auto_save_area)
    {
        Enable();
    }
    else
    {
        Disable();
    }
}

std::size_t CAutoSaveAreaFeature::HeapBytes() const noexcept
{
    return m_writer.HeapBytes();
}

void CAutoSaveAreaFeature::OnImagesChanged(const OverlayRegistry& registry)
{
    if (!m_enabled || m_area_prefix.empty())
    {
        return;
    }
    std::string_view area;
    for (const ProgramImage* img : registry.Installed())
    {
        if (img != nullptr && img->name != nullptr &&
            std::string_view(img->name).starts_with(m_area_prefix))
        {
            area = img->name;
            break;
        }
    }
    if (!area.empty() && area != m_active_area)
    {
        m_active_area = std::string(area);
        m_pending_capture = true;
        m_settle_target_vsync = 0U;
    }
}

bool CAutoSaveAreaFeature::ShouldCapture(std::uint64_t vsync) noexcept
{
    if (!m_enabled || !m_pending_capture || m_save_path.empty())
    {
        return false;
    }
    if (m_settle_target_vsync == 0U)
    {
        m_settle_target_vsync = vsync + kAreaSettleVBlanks;
    }
    return vsync >= m_settle_target_vsync;
}

}
