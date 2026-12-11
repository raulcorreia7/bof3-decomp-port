#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <string_view>
#include <utility>

namespace engine
{

template <std::size_t N> struct StackString
{
    static_assert(N > 0U, "StackString capacity must be > 0");

    std::array<char, N> buf{};
    std::size_t length = 0U;

    [[nodiscard]] const char* Data() const noexcept { return buf.data(); }

    [[nodiscard]] const char* CStr() const noexcept { return buf.data(); }

    [[nodiscard]] std::size_t Size() const noexcept { return length; }

    [[nodiscard]] std::string_view View() const noexcept { return {buf.data(), length}; }
};

template <std::size_t N = 96U, typename... Args>
[[nodiscard]] StackString<N> FormatStack(std::format_string<Args...> fmt, Args&&... args)
{
    StackString<N> out{};
    const auto res = std::format_to_n(out.buf.data(), static_cast<std::ptrdiff_t>(N - 1U), fmt,
                                      std::forward<Args>(args)...);
    *res.out = '\0';
    out.length = static_cast<std::size_t>(res.out - out.buf.data());
    return out;
}

struct FrameSample
{
    float total_ms = 0.0F;
    float sim_ms = 0.0F;
    float input_step_ms = 0.0F;
    float gpu_ms = 0.0F;
    float present_ms = 0.0F;
    float pace_ms = 0.0F;
    float audio_fill_ms = 0.0F;
    float spu_pull_us = 0.0F;
    std::uint32_t vblanks = 0U;
    std::uint32_t gpu_batches = 0U;
    std::uint32_t gpu_tris = 0U;
    std::uint32_t gpu_hazards = 0U;
};

struct MetricsSummary
{
    float display_fps = 0.0F;
    float sim_hz = 0.0F;
    float avg_ms = 0.0F;
    float min_ms = 0.0F;
    float max_ms = 0.0F;
    float p95_ms = 0.0F;
    float p99_ms = 0.0F;
    float one_pct_low_fps = 0.0F;
    float jitter_ms = 0.0F;
    float sim_avg_ms = 0.0F;
    float input_step_avg_ms = 0.0F;
    float input_step_max_ms = 0.0F;
    float gpu_avg_ms = 0.0F;
    float present_avg_ms = 0.0F;
    float pace_avg_ms = 0.0F;
    float spu_avg_us = 0.0F;
    float spu_max_us = 0.0F;
};

class MetricsTracker
{
public:
    static constexpr std::size_t kHistorySize = 240U;
    static constexpr std::size_t kOverlayNameCapacity = 64U;

    void Reset() noexcept;
    void PushSample(const FrameSample& sample) noexcept;

    [[nodiscard]] std::size_t Count() const noexcept { return m_count; }

    [[nodiscard]] const FrameSample& SampleAt(std::size_t chronological_index) const noexcept;
    [[nodiscard]] const FrameSample& Latest() const noexcept;

    [[nodiscard]] MetricsSummary ComputeSummary() const noexcept;

    void SetActiveOverlay(std::string_view name) noexcept;
    [[nodiscard]] std::string_view ActiveOverlay() const noexcept;

    void SetInputPollUs(float us) noexcept { m_input_poll_us = us; }

    [[nodiscard]] float InputPollUs() const noexcept { return m_input_poll_us; }

private:
    std::array<FrameSample, kHistorySize> m_ring{};
    std::size_t m_head = 0U;
    std::size_t m_count = 0U;
    std::array<char, kOverlayNameCapacity> m_active_overlay{};
    std::size_t m_active_overlay_len = 0U;
    float m_input_poll_us = 0.0F;
};

/// Bounded ring of per-frame timing samples for soak/observe reports (O(1) memory).
class FrametimeRing
{
public:
    static constexpr std::size_t kCapacity = 2048U;

    void Reset() noexcept;
    void Push(double sample) noexcept;

    [[nodiscard]] std::size_t Count() const noexcept { return m_count; }

    [[nodiscard]] double SampleAt(std::size_t chronological_index) const noexcept;
    [[nodiscard]] double Percentile(double fraction) const noexcept;

private:
    std::array<double, kCapacity> m_ring{};
    std::size_t m_head = 0U;
    std::size_t m_count = 0U;
};

} // namespace engine
