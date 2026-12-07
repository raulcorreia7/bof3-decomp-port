#include "core/frame_clock.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numeric>
#include <utility>

namespace bof3 {
namespace {
constexpr std::int64_t kScaleDen = 100;
constexpr std::int64_t kMaxRateDen = 100'000;

SpeedRatio NormalizeSpeed(std::int64_t num, std::int64_t den) noexcept {
    if (num <= 0 || den <= 0) {
        return {1, 1};
    }
    const double scaled = std::clamp(static_cast<double>(num) / static_cast<double>(den),
                                     FrameClock::kMinSpeedScale, FrameClock::kMaxSpeedScale);
    const auto q_num = std::max<std::int64_t>(1, std::llround(scaled * kScaleDen));
    const std::int64_t g = std::gcd(q_num, kScaleDen);
    return {q_num / g, kScaleDen / g};
}
}  // namespace

FrameClock::FrameClock(VideoStandard standard) noexcept : FrameClock(TickRateFor(standard)) {}

FrameClock::FrameClock(TickRate rate) noexcept {
    SetTickRate(rate);
}

void FrameClock::SetVideoStandard(VideoStandard standard) noexcept {
    SetTickRate(TickRateFor(standard));
}

void FrameClock::SetTickRate(TickRate rate) noexcept {
    if (rate.num <= 0 || rate.den <= 0 || rate.den > kMaxRateDen) {
        rate = TickRateFor(VideoStandard::Ntsc);
    }
    const std::int64_t g = std::gcd(rate.num, rate.den);
    rate_ = {rate.num / g, rate.den / g};
    UpdateEffectiveRate();
}

void FrameClock::SetSpeedScale(double scale) noexcept {
    if (!std::isfinite(scale)) {
        return;
    }
    const double clamped = std::clamp(scale, kMinSpeedScale, kMaxSpeedScale);
    SetSpeedRatio(std::llround(clamped * kScaleDen), kScaleDen);
}

void FrameClock::SetSpeedRatio(std::int64_t num, std::int64_t den) noexcept {
    speed_ = NormalizeSpeed(num, den);
    UpdateEffectiveRate();
}

void FrameClock::SetPaused(bool paused) noexcept {
    paused_ = paused;
    if (!paused_) {
        pending_single_steps_ = 0;
    }
}

void FrameClock::RequestSingleStep() noexcept {
    if (paused_) {
        ++pending_single_steps_;
    }
}

void FrameClock::SetMaxFrameDtNs(std::int64_t max_frame_dt_ns) noexcept {
    max_frame_dt_ns_ = std::max<std::int64_t>(0, max_frame_dt_ns);
}

void FrameClock::SetMaxCatchupTicks(std::uint32_t max_catchup_ticks) noexcept {
    max_catchup_ticks_ = std::max<std::uint32_t>(1, max_catchup_ticks);
}

void FrameClock::Reset() noexcept {
    accum_ = 0;
    pending_single_steps_ = 0;
}

double FrameClock::SpeedScale() const noexcept {
    return static_cast<double>(speed_.num) / static_cast<double>(speed_.den);
}

std::int64_t FrameClock::VBlankDurationNs() const noexcept {
    return (kNsPerSecond * rate_.den + (rate_.num / 2)) / rate_.num;
}

double FrameClock::Alpha() const noexcept {
    return static_cast<double>(accum_) / static_cast<double>(period_units_);
}

void FrameClock::UpdateEffectiveRate() noexcept {
    const std::int64_t g1 = std::gcd(rate_.num, speed_.den);
    const std::int64_t g2 = std::gcd(speed_.num, rate_.den);
    const std::int64_t num = (rate_.num / g1) * (speed_.num / g2);
    const std::int64_t den = (rate_.den / g2) * (speed_.den / g1);
    const std::int64_t old_period = period_units_;
    eff_num_ = num;
    period_units_ = kNsPerSecond * den;
    if (old_period > 0 && accum_ > 0) {
        const double frac = static_cast<double>(accum_) / static_cast<double>(old_period);
        accum_ = std::clamp<std::int64_t>(std::llround(frac * static_cast<double>(period_units_)),
                                          0, period_units_ - 1);
    }
}

std::int64_t FrameClock::TimeToNextTickNs() const noexcept {
    const std::int64_t rem = period_units_ - accum_;
    return (rem + eff_num_ - 1) / eff_num_;
}

StepPlan FrameClock::Advance(std::int64_t host_dt_ns) noexcept {
    if (paused_) {
        if (pending_single_steps_ > 0) {
            --pending_single_steps_;
            accum_ = 0;
            ++total_vblanks_;
            return {1, 0.0, TimeToNextTickNs(), false};
        }
        return {0, Alpha(), TimeToNextTickNs(), false};
    }

    bool clamped = false;
    std::int64_t dt = std::max<std::int64_t>(0, host_dt_ns);
    if (max_frame_dt_ns_ > 0 && dt > max_frame_dt_ns_) {
        dt = max_frame_dt_ns_;
        clamped = true;
    }

    accum_ += dt * eff_num_;
    std::int64_t ticks = accum_ / period_units_;
    accum_ %= period_units_;

    if (std::cmp_greater(ticks, max_catchup_ticks_)) {
        ticks = static_cast<std::int64_t>(max_catchup_ticks_);
        accum_ = 0;
        clamped = true;
    }

    const auto vblanks = static_cast<std::uint32_t>(ticks);
    total_vblanks_ += vblanks;
    return {vblanks, Alpha(), TimeToNextTickNs(), clamped};
}

}  // namespace bof3
