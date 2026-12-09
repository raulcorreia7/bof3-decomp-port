#include "engine/frame_clock.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>

#define CHECK(expr) ::engine::test::Check((expr), #expr, __FILE__, __LINE__)

namespace engine::test
{
namespace
{
constexpr std::int64_t kMs = 1'000'000;
constexpr std::int64_t kSec = 1'000'000'000;
int g_failures = 0;

void Check(bool ok, const char* what, const char* file, int line)
{
    if (!ok)
    {
        std::fprintf(stderr, "%s:%d: FAILED: %s\n", file, line, what);
        ++g_failures;
    }
}

bool Near(double a, double b)
{
    return std::abs(a - b) <= 1e-9;
}

void RunDrift(VideoStandard std, std::int64_t hz, std::int64_t frames, std::uint64_t want)
{
    FrameClock clock(std);
    std::int64_t prev_ns = 0;
    std::uint64_t sum = 0;
    bool ok = true;
    for (std::int64_t i = 0; i < frames; ++i)
    {
        const std::int64_t next_ns = ((i + 1) * kSec) / hz;
        const StepPlan p = clock.Advance(next_ns - prev_ns);
        prev_ns = next_ns;
        sum += p.vblanks;
        ok = ok && p.vblanks <= 1U && !p.clamped && p.alpha >= 0.0 && p.alpha < 1.0 &&
             p.time_to_next_tick_ns > 0;
    }
    CHECK(ok && sum == want && clock.TotalVBlanks() == want);
}

void TestCadenceAndZeroDrift()
{
    auto ntsc_ticks = [](std::int64_t hz)
    { return static_cast<std::uint64_t>((((1'000'000 * kSec) / hz) * 3) / 50'050'000); };
    RunDrift(VideoStandard::Ntsc, 60, 1'000'000, ntsc_ticks(60));
    RunDrift(VideoStandard::Ntsc, 120, 1'000'000, ntsc_ticks(120));
    RunDrift(VideoStandard::Ntsc, 144, 1'000'000, ntsc_ticks(144));
    RunDrift(VideoStandard::Pal, 60, 6000, 5000U);
    RunDrift(VideoStandard::Pal, 120, 12000, 5000U);

    FrameClock pal(VideoStandard::Pal);
    const StepPlan half = pal.Advance(10 * kMs);
    CHECK(half.vblanks == 0U && Near(half.alpha, 0.5) && half.time_to_next_tick_ns == 10 * kMs);
    const StepPlan full = pal.Advance(10 * kMs);
    CHECK(full.vblanks == 1U && full.alpha == 0.0 && full.time_to_next_tick_ns == 20 * kMs);
}

void TestSpeedPauseClampAndReset()
{
    FrameClock fast(VideoStandard::Pal);
    fast.SetSpeedScale(2.0);
    for (int i = 0; i < 100; ++i)
    {
        (void)fast.Advance(20 * kMs);
    }
    CHECK(fast.TotalVBlanks() == 200U && fast.Alpha() == 0.0);
    fast.SetSpeedScale(0.5);
    for (int i = 0; i < 100; ++i)
    {
        (void)fast.Advance(20 * kMs);
    }
    CHECK(fast.TotalVBlanks() == 250U && fast.Alpha() == 0.0);

    FrameClock clock(VideoStandard::Pal);
    (void)clock.Advance(10 * kMs);
    clock.RequestSingleStep(); // Must not queue while unpaused.
    clock.SetPaused(true);
    const StepPlan frozen = clock.Advance(10 * kSec);
    CHECK(frozen.vblanks == 0U && !frozen.clamped && Near(frozen.alpha, 0.5));
    clock.RequestSingleStep();
    const StepPlan step = clock.Advance(0);
    CHECK(step.vblanks == 1U && step.alpha == 0.0 && clock.TotalVBlanks() == 1U);
    CHECK(clock.Advance(20 * kMs).vblanks == 0U);

    clock.SetPaused(false);
    const StepPlan stall = clock.Advance(10 * kSec);
    CHECK(stall.clamped && stall.vblanks == FrameClock::kDefaultMaxCatchupTicks &&
          stall.alpha == 0.0);
    CHECK(clock.Advance(20 * kMs).vblanks == 1U);

    (void)clock.Advance(10 * kMs);
    const std::uint64_t total_before = clock.TotalVBlanks();
    clock.Reset();
    CHECK(clock.Alpha() == 0.0 && clock.TotalVBlanks() == total_before);

    FrameClock huge;
    huge.SetTickRate({100'000'000, 1});
    CHECK(huge.Rate() == TickRateFor(VideoStandard::Ntsc));
    huge.SetMaxFrameDtNs(0);
    const StepPlan overflow_safe = huge.Advance(std::numeric_limits<std::int64_t>::max());
    CHECK(overflow_safe.clamped && overflow_safe.vblanks == FrameClock::kDefaultMaxCatchupTicks &&
          overflow_safe.alpha == 0.0);
}

void TestTurboVBlankRateAtDisplayRates()
{
    constexpr std::int64_t kTicks = 120'000;
    for (const std::int64_t hz : {60, 120, 144})
    {
        for (const std::int64_t speed : {2, 3, 4, 8})
        {
            FrameClock clock(VideoStandard::Ntsc);
            clock.SetSpeedRatio(speed, 1);
            std::int64_t prev_ns = 0;
            std::uint64_t total = 0;
            std::uint32_t most = 0U;
            for (std::int64_t i = 0; i < kTicks; ++i)
            {
                const std::int64_t jitter = ((i % 7) == 0) ? 150'000 : -25'000;
                const std::int64_t next_ns = (((i + 1) * kSec) / hz) + jitter;
                const StepPlan p = clock.Advance(next_ns - prev_ns);
                prev_ns = next_ns;
                total += p.vblanks;
                most = std::max(most, p.vblanks);
            }
            const double wall_s = static_cast<double>(kTicks) / static_cast<double>(hz);
            const double rate = static_cast<double>(total) / wall_s;
            const double want = static_cast<double>(speed) * 60000.0 / 1001.0;
            CHECK(std::abs(rate - want) / want < 0.002);
            CHECK(most <= FrameClock::kDefaultMaxCatchupTicks);
        }
    }
}
} // namespace

} // namespace engine::test

int main()
{
    engine::test::TestCadenceAndZeroDrift();
    engine::test::TestSpeedPauseClampAndReset();
    engine::test::TestTurboVBlankRateAtDisplayRates();
    return engine::test::g_failures == 0 ? 0 : 1;
}
