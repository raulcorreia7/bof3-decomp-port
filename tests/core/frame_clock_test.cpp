#include "core/frame_clock.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>

#define CHECK(...) ::bof3::test::Check((__VA_ARGS__), #__VA_ARGS__, __FILE__, __LINE__)

namespace bof3::test {
namespace {
constexpr std::int64_t kNsPerMs = 1'000'000;
constexpr std::int64_t kNsPerSec = 1'000'000'000;

int g_failures = 0;

void Check(bool ok, const char* what, const char* file, int line) {
    if (ok) {
        return;
    }
    std::fprintf(stderr, "%s:%d: FAILED: %s\n", file, line, what);
    ++g_failures;
}

bool Near(double actual, double expected, double eps = 1e-9) {
    return std::abs(actual - expected) <= eps;
}

void RunNtscHostRateDrift(std::int64_t host_hz, std::int64_t host_frames) {
    FrameClock clock(VideoStandard::Ntsc);
    std::int64_t prev_ns = 0;
    std::uint64_t sum_vblanks = 0;
    std::uint64_t zero_tick_frames = 0;
    bool all_invariants_ok = true;

    for (std::int64_t i = 0; i < host_frames; ++i) {
        const std::int64_t next_ns = ((i + 1) * kNsPerSec) / host_hz;
        const std::int64_t dt_ns = next_ns - prev_ns;
        prev_ns = next_ns;

        const StepPlan plan = clock.Advance(dt_ns);
        sum_vblanks += plan.vblanks;
        if (plan.vblanks == 0U) {
            ++zero_tick_frames;
        }
        if (plan.vblanks > 1U || plan.clamped || plan.alpha < 0.0 || plan.alpha >= 1.0 ||
            plan.time_to_next_tick_ns <= 0) {
            all_invariants_ok = false;
        }
    }

    // Exact rational ticks for NTSC (60000 / 1001 Hz = 3 / 50,050,000 ticks per ns).
    const auto expected_ticks = static_cast<std::uint64_t>((prev_ns * 3) / 50'050'000);
    CHECK(all_invariants_ok);
    CHECK(sum_vblanks == clock.TotalVBlanks());
    CHECK(clock.TotalVBlanks() == expected_ticks);
    CHECK(zero_tick_frames > 0U);
}

void TestDefaultsAndStandards() {
    FrameClock clock;
    CHECK(clock.Rate() == TickRate{60000, 1001});
    CHECK(clock.VBlankDurationNs() == 16'683'333);
    CHECK(clock.Speed() == SpeedRatio{1, 1});
    CHECK(Near(clock.SpeedScale(), 1.0));
    CHECK(!clock.IsPaused());
    CHECK(clock.MaxFrameDtNs() == FrameClock::kDefaultMaxFrameDtNs);
    CHECK(clock.MaxCatchupTicks() == FrameClock::kDefaultMaxCatchupTicks);
    CHECK(clock.TotalVBlanks() == 0U);
    CHECK(Near(clock.Alpha(), 0.0));

    const FrameClock pal(VideoStandard::Pal);
    CHECK(pal.Rate() == TickRate{50, 1});
    CHECK(pal.VBlankDurationNs() == 20'000'000);

    const FrameClock reduced(TickRate{120, 2});
    CHECK(reduced.Rate() == TickRate{60, 1});
    CHECK(reduced.VBlankDurationNs() == 16'666'667);

    const FrameClock invalid_ctor(TickRate{0, 1});
    CHECK(invalid_ctor.Rate() == TickRate{60000, 1001});

    clock.SetVideoStandard(VideoStandard::Pal);
    CHECK(clock.Rate() == TickRate{50, 1});
    CHECK(clock.VBlankDurationNs() == 20'000'000);
    clock.SetTickRate(TickRate{-60, 1});
    clock.SetTickRate(TickRate{60, 0});
    CHECK(clock.Rate() == TickRate{50, 1});
}

void TestNtscLongRunZeroDrift() {
    // 1,000,000 simulated frames at 60 Hz (~4.63h), 120 Hz (~2.31h), and 144 Hz (~1.93h).
    RunNtscHostRateDrift(60, 1'000'000);
    RunNtscHostRateDrift(120, 1'000'000);
    RunNtscHostRateDrift(144, 1'000'000);

    // Exact 1001-second boundary: 60,060 frames at 60 Hz = exactly 60,000 NTSC VBlanks, alpha == 0.
    FrameClock exact(VideoStandard::Ntsc);
    std::int64_t prev_ns = 0;
    StepPlan last{};
    for (std::int64_t i = 0; i < 60'060; ++i) {
        const std::int64_t next_ns = ((i + 1) * kNsPerSec) / 60;
        last = exact.Advance(next_ns - prev_ns);
        prev_ns = next_ns;
    }
    CHECK(prev_ns == 1001 * kNsPerSec);
    CHECK(exact.TotalVBlanks() == 60'000U);
    CHECK(last.alpha == 0.0);
    CHECK(last.time_to_next_tick_ns == 16'683'334);
}

void TestPalCadenceOnHostDisplays() {
    auto check_pal = [](std::int64_t host_hz, std::int64_t seconds) {
        FrameClock clock(VideoStandard::Pal);
        const std::int64_t total_frames = host_hz * seconds;
        std::int64_t prev_ns = 0;
        std::int64_t ones = 0;
        std::int64_t zeros = 0;
        bool ok = true;

        for (std::int64_t i = 0; i < total_frames; ++i) {
            const std::int64_t next_ns = ((i + 1) * kNsPerSec) / host_hz;
            const StepPlan plan = clock.Advance(next_ns - prev_ns);
            prev_ns = next_ns;

            ones += plan.vblanks == 1U ? 1 : 0;
            zeros += plan.vblanks == 0U ? 1 : 0;
            if (plan.vblanks > 1U || plan.clamped || plan.alpha < 0.0 || plan.alpha >= 1.0 ||
                plan.time_to_next_tick_ns <= 0 || plan.time_to_next_tick_ns > 20 * kNsPerMs) {
                ok = false;
            }
        }
        CHECK(ok);
        CHECK(clock.TotalVBlanks() == static_cast<std::uint64_t>(50 * seconds));
        CHECK(ones == 50 * seconds);
        CHECK(zeros == total_frames - (50 * seconds));
        CHECK(clock.Alpha() == 0.0);
    };

    check_pal(60, 100);
    check_pal(120, 100);

    FrameClock half(VideoStandard::Pal);
    const StepPlan first = half.Advance(10 * kNsPerMs);
    CHECK(first.vblanks == 0U && Near(first.alpha, 0.5) &&
          first.time_to_next_tick_ns == 10 * kNsPerMs && !first.clamped);
    const StepPlan second = half.Advance(10 * kNsPerMs);
    CHECK(second.vblanks == 1U && second.alpha == 0.0 &&
          second.time_to_next_tick_ns == 20 * kNsPerMs && !second.clamped);
}

void TestHybridSleepPacing() {
    FrameClock clock(VideoStandard::Ntsc);
    std::int64_t sleep_ns = clock.Advance(0).time_to_next_tick_ns;
    std::int64_t elapsed_ns = 0;
    bool all_single_tick = true;

    for (int i = 0; i < 10'000; ++i) {
        elapsed_ns += sleep_ns;
        const StepPlan plan = clock.Advance(sleep_ns);
        if (plan.vblanks != 1U || plan.clamped) {
            all_single_tick = false;
        }
        sleep_ns = plan.time_to_next_tick_ns;
    }

    // 10,000 NTSC VBlanks = 10,000 * 1001 / 60,000 s = 166,833,333,333.33... ns.
    CHECK(all_single_tick);
    CHECK(clock.TotalVBlanks() == 10'000U);
    CHECK(elapsed_ns >= 166'833'333'333 && elapsed_ns <= 166'833'333'334);
}

void TestSpeedScaleAndRatio() {
    auto run_ntsc_speed = [](double scale) {
        FrameClock clock(VideoStandard::Ntsc);
        clock.SetSpeedScale(scale);
        std::int64_t prev_ns = 0;
        bool any_clamped = false;
        for (std::int64_t i = 0; i < 6000; ++i) {
            const std::int64_t next_ns = ((i + 1) * kNsPerSec) / 60;
            const StepPlan plan = clock.Advance(next_ns - prev_ns);
            prev_ns = next_ns;
            any_clamped = any_clamped || plan.clamped;
        }
        CHECK(!any_clamped);
        return clock.TotalVBlanks();
    };

    CHECK(run_ntsc_speed(2.0) == static_cast<std::uint64_t>((100 * kNsPerSec * 6) / 50'050'000));
    CHECK(run_ntsc_speed(4.0) == static_cast<std::uint64_t>((100 * kNsPerSec * 12) / 50'050'000));

    FrameClock pal(VideoStandard::Pal);
    pal.SetSpeedScale(0.5);
    CHECK(pal.Speed() == SpeedRatio{1, 2});
    for (int i = 0; i < 100; ++i) {
        (void)pal.Advance(20 * kNsPerMs);
    }
    CHECK(pal.TotalVBlanks() == 50U && pal.Alpha() == 0.0);

    pal.SetSpeedRatio(1, 3);
    CHECK(pal.Speed() == SpeedRatio{1, 3});
    for (int i = 0; i < 300; ++i) {
        (void)pal.Advance(20 * kNsPerMs);
    }
    CHECK(pal.TotalVBlanks() == 150U && pal.Alpha() == 0.0);
}

void TestSpeedScaleClampingAndRescale() {
    FrameClock clock(VideoStandard::Pal);
    clock.SetSpeedScale(0.0);
    CHECK(Near(clock.SpeedScale(), FrameClock::kMinSpeedScale));
    clock.SetSpeedScale(-5.0);
    CHECK(Near(clock.SpeedScale(), FrameClock::kMinSpeedScale));
    clock.SetSpeedScale(100.0);
    CHECK(Near(clock.SpeedScale(), FrameClock::kMaxSpeedScale));
    clock.SetSpeedScale(std::numeric_limits<double>::infinity());
    CHECK(Near(clock.SpeedScale(), FrameClock::kMaxSpeedScale));
    clock.SetSpeedScale(-std::numeric_limits<double>::infinity());
    CHECK(Near(clock.SpeedScale(), FrameClock::kMinSpeedScale));

    clock.SetSpeedScale(2.0);
    clock.SetSpeedScale(std::numeric_limits<double>::quiet_NaN());
    CHECK(clock.Speed() == SpeedRatio{2, 1});

    clock.SetSpeedScale(1.0);
    (void)clock.Advance(10 * kNsPerMs);
    CHECK(Near(clock.Alpha(), 0.5));
    clock.SetSpeedScale(0.5);
    CHECK(Near(clock.Alpha(), 0.5));
    clock.SetSpeedScale(1.0);
    CHECK(Near(clock.Alpha(), 0.5));
}

void TestPauseAndSingleStep() {
    FrameClock clock(VideoStandard::Pal);
    (void)clock.Advance(10 * kNsPerMs);
    CHECK(Near(clock.Alpha(), 0.5) && clock.TotalVBlanks() == 0U);

    // Single-step while unpaused must not queue a phantom step for later.
    clock.RequestSingleStep();
    clock.SetPaused(true);
    CHECK(clock.IsPaused());

    const StepPlan frozen1 = clock.Advance(100 * kNsPerMs);
    CHECK(frozen1.vblanks == 0U && !frozen1.clamped && Near(frozen1.alpha, 0.5) &&
          frozen1.time_to_next_tick_ns == 10 * kNsPerMs);
    const StepPlan frozen2 = clock.Advance(10 * kNsPerSec);
    CHECK(frozen2.vblanks == 0U && !frozen2.clamped && Near(frozen2.alpha, 0.5) &&
          clock.TotalVBlanks() == 0U);

    clock.RequestSingleStep();
    const StepPlan step1 = clock.Advance(0);
    CHECK(step1.vblanks == 1U && !step1.clamped && step1.alpha == 0.0 &&
          clock.TotalVBlanks() == 1U);
    const StepPlan after = clock.Advance(20 * kNsPerMs);
    CHECK(after.vblanks == 0U && !after.clamped && clock.TotalVBlanks() == 1U);

    clock.RequestSingleStep();
    clock.RequestSingleStep();
    clock.SetPaused(false);
    const StepPlan resumed = clock.Advance(10 * kNsPerMs);
    CHECK(resumed.vblanks == 0U && Near(resumed.alpha, 0.5) && clock.TotalVBlanks() == 1U);
}

void TestNegativeDtClampingAndReset() {
    FrameClock clock(VideoStandard::Pal);
    (void)clock.Advance(5 * kNsPerMs);

    const StepPlan zero = clock.Advance(0);
    CHECK(zero.vblanks == 0U && !zero.clamped && Near(zero.alpha, 0.25));
    const StepPlan neg = clock.Advance(-20 * kNsPerMs);
    CHECK(neg.vblanks == 0U && !neg.clamped && Near(neg.alpha, 0.25));

    // 10-second stall hits spiral-of-death cap and discards backlog cleanly.
    const StepPlan stall = clock.Advance(10 * kNsPerSec);
    CHECK(stall.clamped && stall.vblanks == FrameClock::kDefaultMaxCatchupTicks &&
          stall.alpha == 0.0);
    const StepPlan recovery = clock.Advance(20 * kNsPerMs);
    CHECK(!recovery.clamped && recovery.vblanks == 1U && recovery.alpha == 0.0);

    // Custom dt clamp without hitting catchup cap.
    clock.SetMaxFrameDtNs(100 * kNsPerMs);
    clock.SetMaxCatchupTicks(20U);
    const StepPlan dt_clamped = clock.Advance(10 * kNsPerSec);
    CHECK(dt_clamped.clamped && dt_clamped.vblanks == 5U && dt_clamped.alpha == 0.0);

    // Catchup cap without hitting dt clamp (200ms at 4x PAL = 40 ticks > 8).
    clock.SetMaxFrameDtNs(250 * kNsPerMs);
    clock.SetMaxCatchupTicks(8U);
    clock.SetSpeedScale(4.0);
    const StepPlan catchup_clamped = clock.Advance(200 * kNsPerMs);
    CHECK(catchup_clamped.clamped && catchup_clamped.vblanks == 8U && catchup_clamped.alpha == 0.0);

    // Reset clears fractional accumulator without losing rate, speed, or monotonic TotalVBlanks.
    clock.SetSpeedScale(1.0);
    (void)clock.Advance(10 * kNsPerMs);
    const std::uint64_t total_before = clock.TotalVBlanks();
    CHECK(Near(clock.Alpha(), 0.5));
    clock.Reset();
    CHECK(clock.Alpha() == 0.0 && clock.TotalVBlanks() == total_before &&
          clock.Rate() == TickRate{50, 1} && clock.Speed() == SpeedRatio{1, 1});
}

void TestHighPrecisionCustomRate128Bit() {
    // 59,940,059 / 1,000,000 Hz => tick_den = 10^15, step_per_ns * dt overflows 64 bits.
    // 10^15 / 59,940,059 = 16,683,333.595... ns => rounds to 16,683,334 ns.
    FrameClock clock(TickRate{59'940'059, 1'000'000});
    CHECK(clock.VBlankDurationNs() == 16'683'334);

    bool ok = true;
    for (int i = 0; i < 6000; ++i) {
        const StepPlan plan = clock.Advance(16'666'667);
        if (plan.vblanks > 1U || plan.clamped || plan.alpha < 0.0 || plan.alpha >= 1.0 ||
            plan.time_to_next_tick_ns <= 0) {
            ok = false;
        }
    }
    // 6000 * 16,666,667 ns = 100,000,002,000 ns => floor(100.000002 * 59.940059) = 5994 ticks.
    CHECK(ok);
    CHECK(clock.TotalVBlanks() == 5994U);
}

}

}

int main() {
    bof3::test::TestDefaultsAndStandards();
    bof3::test::TestNtscLongRunZeroDrift();
    bof3::test::TestPalCadenceOnHostDisplays();
    bof3::test::TestHybridSleepPacing();
    bof3::test::TestSpeedScaleAndRatio();
    bof3::test::TestSpeedScaleClampingAndRescale();
    bof3::test::TestPauseAndSingleStep();
    bof3::test::TestNegativeDtClampingAndReset();
    bof3::test::TestHighPrecisionCustomRate128Bit();

    if (bof3::test::g_failures != 0) {
        return 1;
    }
    std::printf("frame_clock tests: all passed\n");
    return 0;
}
