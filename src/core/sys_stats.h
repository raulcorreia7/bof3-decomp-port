#pragma once

#include <cstdint>

namespace core
{

struct ProcessSystemStats
{
    std::uint64_t rss_bytes = 0U;
    float cpu_usage_pct = 0.0F;
};

// Samples process resident memory and CPU usage (cached at ~4 Hz to avoid per-frame syscalls).
[[nodiscard]] ProcessSystemStats SampleProcessSystemStats() noexcept;

} // namespace core
