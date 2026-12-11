#include "engine/metrics.h"

#include "core/math.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string_view>

namespace engine
{
namespace
{
constexpr float kMsPerSecond = 1000.0F;
constexpr double kP95Rank = 0.95;
constexpr double kP99Rank = 0.99;
constexpr std::size_t kPercentDivisor = 100U;
constexpr std::size_t kPercentRoundUp = 99U;

std::size_t PercentileIndex(std::size_t count, double fraction) noexcept
{
    const auto rank = static_cast<std::size_t>(std::ceil(fraction * static_cast<double>(count)));
    if (rank == 0U)
    {
        return 0U;
    }
    return std::min(count - 1U, rank - 1U);
}

void FillPercentiles(std::array<float, MetricsTracker::kHistorySize>& totals, std::size_t count,
                     MetricsSummary& out) noexcept
{
    auto* const end_it = totals.begin() + static_cast<std::ptrdiff_t>(count);

    const std::size_t p95_idx = PercentileIndex(count, kP95Rank);
    std::nth_element(totals.begin(), totals.begin() + static_cast<std::ptrdiff_t>(p95_idx), end_it);
    out.p95_ms = totals[p95_idx];

    const std::size_t p99_idx = PercentileIndex(count, kP99Rank);
    std::nth_element(totals.begin(), totals.begin() + static_cast<std::ptrdiff_t>(p99_idx), end_it);
    out.p99_ms = totals[p99_idx];

    const std::size_t slow_count =
        std::max<std::size_t>(1U, (count + kPercentRoundUp) / kPercentDivisor);
    const std::size_t slow_start = count - slow_count;
    std::nth_element(totals.begin(), totals.begin() + static_cast<std::ptrdiff_t>(slow_start),
                     end_it);
    double slow_sum = 0.0;
    for (std::size_t i = slow_start; i < count; ++i)
    {
        slow_sum += static_cast<double>(totals[i]);
    }
    const double slow_avg = slow_sum / static_cast<double>(slow_count);
    out.one_pct_low_fps = slow_avg > 0.0 ? static_cast<float>(kMsPerSecond / slow_avg) : 0.0F;
}

float ComputeJitterMs(const std::array<float, MetricsTracker::kHistorySize>& totals,
                      std::size_t count, double avg_d) noexcept
{
    double var_sum = 0.0;
    for (std::size_t i = 0U; i < count; ++i)
    {
        const double diff = static_cast<double>(totals[i]) - avg_d;
        var_sum += diff * diff;
    }
    return static_cast<float>(std::sqrt(var_sum / static_cast<double>(count)));
}

struct SampleSums
{
    double total = 0.0;
    double sim = 0.0;
    double input_step = 0.0;
    double gpu = 0.0;
    double present = 0.0;
    double pace = 0.0;
    double spu = 0.0;
    std::uint64_t vblanks = 0U;
    std::size_t sim_frames = 0U;
};

SampleSums AccumulateSamples(const MetricsTracker& tracker,
                             std::array<float, MetricsTracker::kHistorySize>& totals,
                             MetricsSummary& out) noexcept
{
    SampleSums sums{};
    out.min_ms = tracker.SampleAt(0U).total_ms;
    out.max_ms = out.min_ms;
    for (std::size_t i = 0U; i < tracker.Count(); ++i)
    {
        const FrameSample& s = tracker.SampleAt(i);
        totals[i] = s.total_ms;
        sums.total += static_cast<double>(s.total_ms);
        sums.sim += s.vblanks > 0U ? static_cast<double>(s.sim_ms) : 0.0;
        sums.input_step += s.vblanks > 0U ? static_cast<double>(s.input_step_ms) : 0.0;
        sums.sim_frames += s.vblanks > 0U ? 1U : 0U;
        sums.gpu += static_cast<double>(s.gpu_ms);
        sums.present += static_cast<double>(s.present_ms);
        sums.pace += static_cast<double>(s.pace_ms);
        sums.spu += static_cast<double>(s.spu_pull_us);
        sums.vblanks += s.vblanks;
        out.min_ms = std::min(out.min_ms, s.total_ms);
        out.max_ms = std::max(out.max_ms, s.total_ms);
        out.spu_max_us = std::max(out.spu_max_us, s.spu_pull_us);
        out.input_step_max_ms = s.vblanks > 0U ? std::max(out.input_step_max_ms, s.input_step_ms)
                                               : out.input_step_max_ms;
    }
    return sums;
}

std::size_t RingChronologicalIndex(std::size_t head, std::size_t count, std::size_t capacity,
                                   std::size_t chronological_index) noexcept
{
    const std::size_t clamped = std::min(chronological_index, count - 1U);
    const std::size_t oldest = (head + capacity - count) % capacity;
    return (oldest + clamped) % capacity;
}

}

void MetricsTracker::Reset() noexcept
{
    m_ring.fill(FrameSample{});
    m_head = 0U;
    m_count = 0U;
    m_active_overlay.fill('\0');
    m_active_overlay_len = 0U;
    m_input_poll_us = 0.0F;
}

void MetricsTracker::PushSample(const FrameSample& sample) noexcept
{
    m_ring[m_head] = sample;
    m_head = (m_head + 1U) % kHistorySize;
    if (m_count < kHistorySize)
    {
        ++m_count;
    }
}

const FrameSample& MetricsTracker::SampleAt(std::size_t chronological_index) const noexcept
{
    if (m_count == 0U)
    {
        return m_ring[0];
    }
    return m_ring[RingChronologicalIndex(m_head, m_count, kHistorySize, chronological_index)];
}

const FrameSample& MetricsTracker::Latest() const noexcept
{
    if (m_count == 0U)
    {
        return m_ring[0];
    }
    const std::size_t newest = (m_head + kHistorySize - 1U) % kHistorySize;
    return m_ring[newest];
}

MetricsSummary MetricsTracker::ComputeSummary() const noexcept
{
    MetricsSummary out{};
    if (m_count == 0U)
    {
        return out;
    }
    std::array<float, kHistorySize> totals{};
    const SampleSums sums = AccumulateSamples(*this, totals, out);
    const auto count_d = static_cast<double>(m_count);
    const double avg_d = sums.total / count_d;
    out.avg_ms = static_cast<float>(avg_d);
    out.display_fps = avg_d > 0.0 ? static_cast<float>(kMsPerSecond / avg_d) : 0.0F;
    out.sim_hz =
        sums.total > 0.0
            ? static_cast<float>((static_cast<double>(sums.vblanks) * kMsPerSecond) / sums.total)
            : 0.0F;
    out.sim_avg_ms = sums.sim_frames > 0U
                         ? static_cast<float>(sums.sim / static_cast<double>(sums.sim_frames))
                         : 0.0F;
    out.input_step_avg_ms =
        sums.sim_frames > 0U
            ? static_cast<float>(sums.input_step / static_cast<double>(sums.sim_frames))
            : 0.0F;
    out.gpu_avg_ms = static_cast<float>(sums.gpu / count_d);
    out.present_avg_ms = static_cast<float>(sums.present / count_d);
    out.pace_avg_ms = static_cast<float>(sums.pace / count_d);
    out.spu_avg_us = static_cast<float>(sums.spu / count_d);
    out.jitter_ms = ComputeJitterMs(totals, m_count, avg_d);
    FillPercentiles(totals, m_count, out);
    return out;
}

void MetricsTracker::SetActiveOverlay(std::string_view name) noexcept
{
    const std::size_t n = std::min(name.size(), kOverlayNameCapacity - 1U);
    if (n > 0U)
    {
        std::memcpy(m_active_overlay.data(), name.data(), n);
    }
    m_active_overlay[n] = '\0';
    m_active_overlay_len = n;
}

std::string_view MetricsTracker::ActiveOverlay() const noexcept
{
    return {m_active_overlay.data(), m_active_overlay_len};
}

void FrametimeRing::Reset() noexcept
{
    m_ring.fill(0.0);
    m_head = 0U;
    m_count = 0U;
}

void FrametimeRing::Push(double sample) noexcept
{
    m_ring[m_head] = sample;
    m_head = (m_head + 1U) % kCapacity;
    if (m_count < kCapacity)
    {
        ++m_count;
    }
}

double FrametimeRing::SampleAt(std::size_t chronological_index) const noexcept
{
    if (m_count == 0U)
    {
        return 0.0;
    }
    return m_ring[RingChronologicalIndex(m_head, m_count, kCapacity, chronological_index)];
}

double FrametimeRing::Percentile(double fraction) const noexcept
{
    if (m_count == 0U)
    {
        return 0.0;
    }
    std::array<double, kCapacity> scratch{};
    for (std::size_t i = 0U; i < m_count; ++i)
    {
        scratch[i] = SampleAt(i);
    }
    const auto clamped = core::Clamp(fraction, 0.0, 1.0);
    const auto at = static_cast<std::size_t>(clamped * static_cast<double>(m_count - 1U));
    auto* const end_it = scratch.begin() + static_cast<std::ptrdiff_t>(m_count);
    std::nth_element(scratch.begin(), scratch.begin() + static_cast<std::ptrdiff_t>(at), end_it);
    return scratch[at];
}

}
