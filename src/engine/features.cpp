#include "engine/features.h"

#include "core/fs.h"
#include "core/rewind.h"
#include "engine/cheats.h"
#include "engine/crash.h"
#include "engine/metrics.h"
#include "engine/options.h"
#include "engine/saves.h"
#include "engine/worker.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <ranges>
#include <span>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace engine
{
namespace
{
template <typename Fn>
void ForEachAllowed(const std::vector<IFeature*>& features, bool vanilla, Fn&& fn)
{
    for (IFeature* feature : features)
    {
        if (vanilla && feature->VanillaDisabled())
        {
            feature->Disable();
            continue;
        }
        fn(*feature);
    }
}
} // namespace

void CFeatureRegistry::Register(IFeature& feature)
{
    if (std::ranges::find(m_features, &feature) == m_features.end())
    {
        m_features.push_back(&feature);
    }
}

void CFeatureRegistry::EnableAll(bool vanilla)
{
    ForEachAllowed(m_features, vanilla, [](IFeature& feature) { feature.Enable(); });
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
    ForEachAllowed(m_features, vanilla,
                   [&settings](IFeature& feature) { feature.OnSettings(settings); });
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
    SetEnabled(settings.rewind_enabled);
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
    SetEnabled(settings.metrics_hud_mode > 0 || settings.show_fps);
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
    SetEnabled(settings.input_display);
}

int CWidescreenFeature::ExtraColsForMode(int mode) noexcept
{
    constexpr std::array<int, 4> kCols = {kExtraColsOff, kExtraCols16x10, kExtraCols16x9,
                                          kExtraCols21x9};
    const auto idx =
        static_cast<std::size_t>(std::clamp(mode, 0, static_cast<int>(kCols.size()) - 1));
    return kCols[idx];
}

void CWidescreenFeature::Disable()
{
    m_aspect_mode = 0;
    m_widescreen_mode = 0;
    if (m_apply != nullptr)
    {
        m_apply(0, 0);
    }
}

void CWidescreenFeature::OnSettings(const Settings& settings)
{
    m_aspect_mode = settings.aspect_mode;
    m_widescreen_mode = settings.widescreen_mode;
    if (m_apply != nullptr)
    {
        m_apply(m_aspect_mode, ExtraCols());
    }
}

void CVideoFiltersFeature::Disable()
{
    m_texture_filter = 0;
    m_output_filter = 0;
    m_post_filter = 0;
    m_linear_filter = false;
    if (m_apply != nullptr)
    {
        m_apply(0, 0, 0, false);
    }
}

void CVideoFiltersFeature::OnSettings(const Settings& settings)
{
    m_texture_filter = settings.tex_3d_filter;
    m_output_filter = settings.present_shader;
    m_post_filter = settings.post_filter;
    m_linear_filter = settings.linear_filter;
    if (m_apply != nullptr)
    {
        m_apply(m_texture_filter, m_output_filter, m_post_filter, m_linear_filter);
    }
}

int CTextureScaleFeature::NormalizeScale(int scale) noexcept
{
    constexpr int kScale2x = 2;
    constexpr int kScale4x = 4;
    if (scale <= 1)
    {
        return 0;
    }
    return scale >= kScale4x ? kScale4x : kScale2x;
}

void CTextureScaleFeature::Disable()
{
    m_scale = 0;
    if (m_apply != nullptr)
    {
        m_apply(0);
    }
}

void CTextureScaleFeature::OnSettings(const Settings& settings)
{
    m_scale = NormalizeScale(settings.texture_scale);
    if (m_apply != nullptr)
    {
        m_apply(m_scale);
    }
}

void CAudioFiltersFeature::Disable()
{
    m_low_pass = false;
    m_device.clear();
    if (m_apply != nullptr)
    {
        m_apply(m_apply_user, false, m_device);
    }
}

void CAudioFiltersFeature::OnSettings(const Settings& settings)
{
    m_low_pass = settings.audio_low_pass;
    m_device = settings.audio_device;
    if (m_apply != nullptr)
    {
        m_apply(m_apply_user, m_low_pass, m_device);
    }
}

void CCrashBackupFeature::Configure(std::filesystem::path dir)
{
    m_dir = std::move(dir);
    m_backup_path = m_dir.empty() ? std::filesystem::path{} : (m_dir / "crash_backup.b3s");
    m_marker_path = m_dir.empty() ? std::filesystem::path{} : (m_dir / "crash_backup.running");
}

void CCrashBackupFeature::Disable()
{
    CFlagFeature::Disable();
    m_pending_prompt = false;
    m_scratch.reset();
}

void CCrashBackupFeature::OnSettings(const Settings& settings)
{
    m_interval_minutes = std::max(0, settings.crash_backup_minutes);
    SetEnabled(m_interval_minutes > 0);
}

std::size_t CCrashBackupFeature::HeapBytes() const noexcept
{
    if (!m_scratch)
    {
        return 0U;
    }
    return sizeof(std::vector<std::uint8_t>) + m_scratch->capacity();
}

void CCrashBackupFeature::BeginSession(bool windowed, bool vanilla)
{
    m_pending_prompt = false;
    if (vanilla || !IsEnabled() || m_marker_path.empty())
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
    if (!IsEnabled() || m_interval_minutes <= 0 || m_backup_path.empty())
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

std::vector<std::uint8_t>& CCrashBackupFeature::ScratchBuffer()
{
    if (!m_scratch)
    {
        m_scratch = std::make_unique<std::vector<std::uint8_t>>();
    }
    return *m_scratch;
}

void CCrashBackupFeature::DiscardScratch() noexcept
{
    if (m_scratch)
    {
        std::vector<std::uint8_t>().swap(*m_scratch);
        m_scratch.reset();
    }
}

bool CCrashBackupFeature::CommitCapture(IFileWorker* worker, std::uint64_t vsync,
                                        std::size_t image_count)
{
    if (!IsEnabled() || !m_scratch || m_scratch->empty() || m_backup_path.empty())
    {
        return false;
    }
    const bool ok = WriteSnapshotBytes(m_backup_path, std::move(*m_scratch), worker);
    DiscardScratch();
    if (ok)
    {
        m_has_captured = true;
        m_pending_image_capture = false;
        m_last_capture_vsync = vsync;
        m_last_image_count = image_count;
        m_seen_image_count = image_count;
    }
    return ok;
}

void CFastStoryFeature::Disable()
{
    const bool was_enabled = IsEnabled();
    CFlagFeature::Disable();
    if (was_enabled && m_hooks != nullptr && m_hooks->apply_fast_story != nullptr)
    {
        m_hooks->apply_fast_story(false);
    }
}

void CFastStoryFeature::OnVBlank(const FeatureVBlankContext& ctx)
{
    if (!IsEnabled() || !ctx.before_step || m_hooks == nullptr ||
        m_hooks->apply_fast_story == nullptr)
    {
        return;
    }
    m_hooks->apply_fast_story(true);
}

void CFastStoryFeature::OnSettings(const Settings& settings)
{
    SetEnabled(settings.fast_story);
}

}
