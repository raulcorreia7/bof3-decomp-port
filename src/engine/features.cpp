#include "engine/features.h"

#include "core/rewind.h"
#include "engine/crash.h"
#include "engine/metrics.h"
#include "engine/options.h"

#include <algorithm>
#include <cstddef>
#include <memory>
#include <ranges>
#include <string_view>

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

}
