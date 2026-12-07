#include "core/frame_clock.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <numeric>

namespace bof3 {
namespace {
using detail::UInt128;

constexpr std::int64_t kMinSpeedNum = 1;
constexpr std::int64_t kMinSpeedDen = 20;
constexpr std::int64_t kMaxSpeedNum = 16;
constexpr std::int64_t kMaxSpeedDen = 1;
constexpr std::int64_t kScalePrecision = 10000;
constexpr std::int64_t kMaxSpeedDenLimit = 1'000'000'000;

struct DivResult128 {
    UInt128 quot;
    UInt128 rem;
};

bool IsZero128(UInt128 v) noexcept {
    return v.hi == 0 && v.lo == 0;
}

bool Less128(UInt128 a, UInt128 b) noexcept {
    return a.hi != b.hi ? a.hi < b.hi : a.lo < b.lo;
}

UInt128 Add128(UInt128 a, UInt128 b) noexcept {
    const std::uint64_t lo = a.lo + b.lo;
    const std::uint64_t carry = lo < a.lo ? 1ULL : 0ULL;
    return {a.hi + b.hi + carry, lo};
}

UInt128 Sub128(UInt128 a, UInt128 b) noexcept {
    const std::uint64_t borrow = a.lo < b.lo ? 1ULL : 0ULL;
    return {a.hi - b.hi - borrow, a.lo - b.lo};
}

UInt128 Mul64(std::uint64_t a, std::uint64_t b) noexcept {
    constexpr std::uint64_t kLowMask = 0xFFFFFFFFULL;
    const std::uint64_t a_lo = a & kLowMask;
    const std::uint64_t a_hi = a >> 32U;
    const std::uint64_t b_lo = b & kLowMask;
    const std::uint64_t b_hi = b >> 32U;

    const std::uint64_t p0 = a_lo * b_lo;
    const std::uint64_t p1 = a_lo * b_hi;
    const std::uint64_t p2 = a_hi * b_lo;
    const std::uint64_t p3 = a_hi * b_hi;

    const std::uint64_t mid = (p0 >> 32U) + (p1 & kLowMask) + (p2 & kLowMask);
    const std::uint64_t lo = (p0 & kLowMask) | (mid << 32U);
    const std::uint64_t hi = p3 + (p1 >> 32U) + (p2 >> 32U) + (mid >> 32U);
    return {hi, lo};
}

UInt128 Mul128By64(UInt128 a, std::uint64_t b) noexcept {
    const UInt128 lo_part = Mul64(a.lo, b);
    return {lo_part.hi + (a.hi * b), lo_part.lo};
}

UInt128 ShiftLeft1(UInt128 v, std::uint64_t bit) noexcept {
    return {(v.hi << 1U) | (v.lo >> 63U), (v.lo << 1U) | bit};
}

DivResult128 DivMod128(UInt128 num, UInt128 den) noexcept {
    if (num.hi == 0 && den.hi == 0) {
        return {{0, num.lo / den.lo}, {0, num.lo % den.lo}};
    }
    if (Less128(num, den)) {
        return {{0, 0}, num};
    }

    UInt128 quot{0, 0};
    UInt128 rem{0, 0};
    for (int i = 127; i >= 0; --i) {
        const auto pos = static_cast<unsigned>(i);
        const std::uint64_t bit =
            pos >= 64U ? ((num.hi >> (pos - 64U)) & 1ULL) : ((num.lo >> pos) & 1ULL);
        const bool carry = (rem.hi >> 63U) != 0ULL;
        rem = ShiftLeft1(rem, bit);
        if (carry || !Less128(rem, den)) {
            rem = Sub128(rem, den);
            if (pos >= 64U) {
                quot.hi |= 1ULL << (pos - 64U);
            } else {
                quot.lo |= 1ULL << pos;
            }
        }
    }
    return {quot, rem};
}

double ToDouble128(UInt128 v) noexcept {
    constexpr double kTwo64 = 0x1p64;
    return (static_cast<double>(v.hi) * kTwo64) + static_cast<double>(v.lo);
}

std::int64_t ClampToInt64(UInt128 v) noexcept {
    constexpr auto kMaxInt64 = static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max());
    if (v.hi != 0 || v.lo > kMaxInt64) {
        return std::numeric_limits<std::int64_t>::max();
    }
    return static_cast<std::int64_t>(v.lo);
}

SpeedRatio ClampSpeedRatio(std::int64_t num, std::int64_t den) noexcept {
    if (num <= 0) {
        return SpeedRatio{kMinSpeedNum, kMinSpeedDen};
    }
    const auto u_num = static_cast<std::uint64_t>(num);
    const auto u_den = static_cast<std::uint64_t>(den);
    if (Less128(Mul64(u_num, static_cast<std::uint64_t>(kMinSpeedDen)),
                Mul64(u_den, static_cast<std::uint64_t>(kMinSpeedNum)))) {
        return SpeedRatio{kMinSpeedNum, kMinSpeedDen};
    }
    if (Less128(Mul64(u_den, static_cast<std::uint64_t>(kMaxSpeedNum)),
                Mul64(u_num, static_cast<std::uint64_t>(kMaxSpeedDen)))) {
        return SpeedRatio{kMaxSpeedNum, kMaxSpeedDen};
    }
    const std::int64_t g = std::gcd(num, den);
    return SpeedRatio{num / g, den / g};
}

}

FrameClock::FrameClock(VideoStandard standard) noexcept {
    SetTickRate(TickRateFor(standard));
}

FrameClock::FrameClock(TickRate rate) noexcept : FrameClock(VideoStandard::Ntsc) {
    SetTickRate(rate);
}

void FrameClock::SetVideoStandard(VideoStandard standard) noexcept {
    SetTickRate(TickRateFor(standard));
}

void FrameClock::SetTickRate(TickRate rate) noexcept {
    if (rate.num <= 0 || rate.den <= 0) {
        return;
    }

    const std::int64_t g = std::gcd(rate.num, rate.den);
    rate.num /= g;
    rate.den /= g;

    const UInt128 old_period = period_units_;
    const std::int64_t ns_gcd = std::gcd(rate.num, kNsPerSecond);
    tick_num_ = static_cast<std::uint64_t>(rate.num / ns_gcd);
    const auto ns_part = static_cast<std::uint64_t>(kNsPerSecond / ns_gcd);
    tick_den_ = Mul64(ns_part, static_cast<std::uint64_t>(rate.den));
    rate_ = rate;
    UpdateEffectiveRate();

    if (!IsZero128(old_period) && !IsZero128(accum_)) {
        if (accum_.hi == 0 && period_units_.hi == 0 && old_period.hi == 0) {
            accum_ = DivMod128(Mul64(accum_.lo, period_units_.lo), old_period).quot;
        } else {
            accum_ = {0, 0};
        }
    }
}

void FrameClock::SetSpeedScale(double scale) noexcept {
    if (std::isnan(scale)) {
        return;
    }
    const double clamped = std::clamp(scale, kMinSpeedScale, kMaxSpeedScale);
    const auto num =
        static_cast<std::int64_t>(std::llround(clamped * static_cast<double>(kScalePrecision)));
    SetSpeedRatio(num, kScalePrecision);
}

void FrameClock::SetSpeedRatio(std::int64_t num, std::int64_t den) noexcept {
    if (den <= 0) {
        return;
    }
    SpeedRatio next = ClampSpeedRatio(num, den);
    if (next.den > kMaxSpeedDenLimit) {
        const double approx = static_cast<double>(next.num) / static_cast<double>(next.den);
        SetSpeedScale(approx);
        return;
    }

    const auto old_den = static_cast<std::uint64_t>(speed_.den);
    const auto new_den = static_cast<std::uint64_t>(next.den);
    if (!IsZero128(accum_) && old_den != new_den) {
        accum_ = DivMod128(Mul128By64(accum_, new_den), {0, old_den}).quot;
    }
    speed_ = next;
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
    max_frame_dt_ns_ = std::max<std::int64_t>(max_frame_dt_ns, 1);
}

void FrameClock::SetMaxCatchupTicks(std::uint32_t max_catchup_ticks) noexcept {
    max_catchup_ticks_ = std::max<std::uint32_t>(max_catchup_ticks, 1U);
}

void FrameClock::Reset() noexcept {
    accum_ = {0, 0};
    pending_single_steps_ = 0;
}

StepPlan FrameClock::Advance(std::int64_t host_dt_ns) noexcept {
    if (paused_) {
        std::uint32_t ticks = 0;
        if (pending_single_steps_ > 0U) {
            --pending_single_steps_;
            ticks = 1U;
            total_vblanks_ += 1U;
            accum_ = {0, 0};
        }
        return StepPlan{ticks, Alpha(), TimeToNextTickNs(), false};
    }

    if (host_dt_ns <= 0) {
        return StepPlan{0U, Alpha(), TimeToNextTickNs(), false};
    }

    bool clamped = false;
    std::int64_t effective_dt_ns = host_dt_ns;
    if (effective_dt_ns > max_frame_dt_ns_) {
        effective_dt_ns = max_frame_dt_ns_;
        clamped = true;
    }

    const UInt128 delta = Mul128By64(step_per_ns_, static_cast<std::uint64_t>(effective_dt_ns));
    const UInt128 total = Add128(accum_, delta);
    const DivResult128 div = DivMod128(total, period_units_);

    std::uint32_t ticks = 0;
    if (div.quot.hi != 0 || div.quot.lo > max_catchup_ticks_) {
        ticks = max_catchup_ticks_;
        accum_ = {0, 0};
        clamped = true;
    } else {
        ticks = static_cast<std::uint32_t>(div.quot.lo);
        accum_ = div.rem;
    }

    total_vblanks_ += ticks;
    return StepPlan{ticks, Alpha(), TimeToNextTickNs(), clamped};
}

double FrameClock::SpeedScale() const noexcept {
    return static_cast<double>(speed_.num) / static_cast<double>(speed_.den);
}

std::int64_t FrameClock::VBlankDurationNs() const noexcept {
    const DivResult128 div = DivMod128(tick_den_, {0, tick_num_});
    UInt128 rounded = div.quot;
    if (div.rem.lo >= tick_num_ - div.rem.lo) {
        rounded = Add128(rounded, {0, 1});
    }
    return ClampToInt64(rounded);
}

double FrameClock::Alpha() const noexcept {
    if (IsZero128(accum_)) {
        return 0.0;
    }
    const double ratio = ToDouble128(accum_) / ToDouble128(period_units_);
    if (ratio >= 1.0) {
        return std::nextafter(1.0, 0.0);
    }
    return ratio < 0.0 ? 0.0 : ratio;
}

void FrameClock::UpdateEffectiveRate() noexcept {
    step_per_ns_ = Mul64(tick_num_, static_cast<std::uint64_t>(speed_.num));
    period_units_ = Mul128By64(tick_den_, static_cast<std::uint64_t>(speed_.den));
}

std::int64_t FrameClock::TimeToNextTickNs() const noexcept {
    const UInt128 remaining = Sub128(period_units_, accum_);
    const DivResult128 div = DivMod128(remaining, step_per_ns_);
    UInt128 ns = div.quot;
    if (!IsZero128(div.rem)) {
        ns = Add128(ns, {0, 1});
    }
    return ClampToInt64(ns);
}

}
