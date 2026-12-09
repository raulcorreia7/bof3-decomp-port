#include "engine/metrics.h"

#include <cmath>
#include <cstddef>
#include <cstdio>
#include <string_view>

#define CHECK(expr) ::engine::test::Check((expr), #expr, __FILE__, __LINE__)

namespace engine::test
{
namespace
{
int g_failures = 0;

void Check(bool ok, const char* what, const char* file, int line)
{
    if (!ok)
    {
        std::fprintf(stderr, "%s:%d: FAILED: %s\n", file, line, what);
        ++g_failures;
    }
}

bool Near(float a, float b, float eps = 0.05F)
{
    return std::fabs(a - b) <= eps;
}

void TestEmptyAndConstantFrames()
{
    MetricsTracker tracker;
    CHECK(tracker.Count() == 0U);
    const MetricsSummary empty = tracker.ComputeSummary();
    CHECK(empty.display_fps == 0.0F);
    CHECK(empty.avg_ms == 0.0F);
    CHECK(empty.jitter_ms == 0.0F);

    for (std::size_t i = 0U; i < 60U; ++i)
    {
        tracker.PushSample(FrameSample{
            .total_ms = 16.6667F,
            .sim_ms = 2.0F,
            .gpu_ms = 4.0F,
            .present_ms = 10.6667F,
            .audio_fill_ms = 28.0F,
            .spu_pull_us = 180.0F,
            .vblanks = 1U,
        });
    }
    const MetricsSummary s = tracker.ComputeSummary();
    CHECK(tracker.Count() == 60U);
    CHECK(Near(s.avg_ms, 16.67F));
    CHECK(Near(s.min_ms, 16.67F));
    CHECK(Near(s.max_ms, 16.67F));
    CHECK(Near(s.p95_ms, 16.67F));
    CHECK(Near(s.p99_ms, 16.67F));
    CHECK(Near(s.display_fps, 60.0F, 0.1F));
    CHECK(Near(s.sim_hz, 60.0F, 0.1F));
    CHECK(Near(s.one_pct_low_fps, 60.0F, 0.1F));
    CHECK(Near(s.jitter_ms, 0.0F, 0.01F));
    CHECK(Near(s.sim_avg_ms, 2.0F));
    CHECK(Near(s.gpu_avg_ms, 4.0F));
    CHECK(Near(s.spu_avg_us, 180.0F));
    CHECK(Near(s.spu_max_us, 180.0F));
}

void TestPercentilesOnePctLowAndRingWrap()
{
    MetricsTracker tracker;
    // Push 300 samples so the 240-sample ring wraps completely.
    // First 60 samples are junk (100 ms) that must be evicted by wrap.
    for (std::size_t i = 0U; i < 60U; ++i)
    {
        tracker.PushSample(FrameSample{.total_ms = 100.0F, .vblanks = 1U});
    }
    // Next 240 samples: values 1.0 .. 240.0 ms in order.
    for (std::size_t i = 1U; i <= MetricsTracker::kHistorySize; ++i)
    {
        tracker.PushSample(FrameSample{
            .total_ms = static_cast<float>(i),
            .spu_pull_us = static_cast<float>(i * 2U),
            .vblanks = 1U,
        });
    }
    CHECK(tracker.Count() == MetricsTracker::kHistorySize);
    CHECK(Near(tracker.SampleAt(0U).total_ms, 1.0F));
    CHECK(Near(tracker.Latest().total_ms, 240.0F));

    const MetricsSummary s = tracker.ComputeSummary();
    CHECK(Near(s.min_ms, 1.0F));
    CHECK(Near(s.max_ms, 240.0F));
    CHECK(Near(s.avg_ms, 120.5F));
    // Nearest-rank 95th percentile of 1..240 = ceil(0.95*240) = 228
    CHECK(Near(s.p95_ms, 228.0F));
    // Nearest-rank 99th percentile of 1..240 = ceil(0.99*240) = 238
    CHECK(Near(s.p99_ms, 238.0F));
    // Slowest 1% of 240 = ceil(2.4) = 3 samples: 238, 239, 240 -> avg 239.0 ms -> 1000/239 fps
    CHECK(Near(s.one_pct_low_fps, 1000.0F / 239.0F, 0.05F));
    CHECK(s.jitter_ms > 60.0F);
    CHECK(Near(s.spu_max_us, 480.0F));
}

void TestOverlayNameAndFormatStack()
{
    MetricsTracker tracker;
    tracker.SetActiveOverlay("emi/etc/game/00");
    CHECK(tracker.ActiveOverlay() == "emi/etc/game/00");

    // Truncation safety for names longer than 63 chars
    const std::string_view long_name =
        "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef_EXTRA";
    tracker.SetActiveOverlay(long_name);
    CHECK(tracker.ActiveOverlay().size() == MetricsTracker::kOverlayNameCapacity - 1U);

    const auto formatted = FormatStack<32>("{} FPS | {:.1f} ms", 60, 16.67F);
    CHECK(formatted.View() == "60 FPS | 16.7 ms");
    CHECK(formatted.CStr()[formatted.Size()] == '\0');

    // Truncation safety for FormatStack
    const auto clipped = FormatStack<8>("1234567890");
    CHECK(clipped.Size() == 7U);
    CHECK(clipped.View() == "1234567");
    CHECK(clipped.CStr()[7] == '\0');
}

void TestFrametimeRingWrapAndPercentiles()
{
    FrametimeRing ring;
    CHECK(ring.Count() == 0U);
    CHECK(ring.Percentile(0.5) == 0.0);
    CHECK(ring.Percentile(0.99) == 0.0);

    // Push 500 old junk samples, then kCapacity sequential samples so all junk wraps out.
    for (std::size_t i = 0U; i < 500U; ++i)
    {
        ring.Push(999.0);
    }
    for (std::size_t i = 1U; i <= FrametimeRing::kCapacity; ++i)
    {
        ring.Push(static_cast<double>(i));
    }
    CHECK(ring.Count() == FrametimeRing::kCapacity);
    CHECK(Near(static_cast<float>(ring.SampleAt(0U)), 1.0F, 0.001F));
    CHECK(Near(static_cast<float>(ring.SampleAt(FrametimeRing::kCapacity - 1U)),
               static_cast<float>(FrametimeRing::kCapacity), 0.001F));
    // 0.5 * (2048 - 1) = 1023 -> sample 1024.0
    CHECK(Near(static_cast<float>(ring.Percentile(0.5)), 1024.0F, 0.001F));
    // 0.99 * (2048 - 1) = 2026 -> sample 2027.0
    CHECK(Near(static_cast<float>(ring.Percentile(0.99)), 2027.0F, 0.001F));
}

} // namespace

int RunMetricsTest()
{
    TestEmptyAndConstantFrames();
    TestPercentilesOnePctLowAndRingWrap();
    TestOverlayNameAndFormatStack();
    TestFrametimeRingWrapAndPercentiles();
    if (g_failures != 0)
    {
        return 1;
    }
    std::printf("metrics tests: all passed\n");
    return 0;
}

} // namespace engine::test

int main()
{
    return engine::test::RunMetricsTest();
}
