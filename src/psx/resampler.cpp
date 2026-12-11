#include "psx/resampler.h"

#include "core/bits.h"
#include "core/math.h"
#include "core/memory.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace psx
{
namespace
{
constexpr std::uint32_t kDefaultDevFrames = 512U;
constexpr std::uint32_t kMinTargetFill = 1024U;
constexpr std::uint32_t kMaxTargetFill = 1536U;
constexpr std::uint32_t kRefillNum = 3U;
constexpr std::uint32_t kRefillDen = 4U;
constexpr std::uint32_t kFastForwardCapHeadroom = 512U;
constexpr std::size_t kDecimateBatchFrames = 256U;
constexpr std::size_t kHermiteTaps = 4U;
constexpr std::size_t kHistLast = 3U;

constexpr double kMaxRateSkew = 0.002;
constexpr double kRateDeadbandFrames = 180.0;
constexpr double kAvailEmaAlpha = 0.01;
constexpr double kPiKp = 0.0006;
constexpr double kPiKi = 0.00001;
constexpr double kMaxIntegral = 0.001;

constexpr float kGainStep = 1.0F / static_cast<float>(AudioRingResampler::kFadeFrames);
constexpr float kMinSample16 = -32768.0F;
constexpr float kMaxSample16 = 32767.0F;
constexpr float kInvSample16Scale = 1.0F / 32768.0F;
constexpr float kMsPerSecondF = 1000.0F;
constexpr float kPercentScale = 100.0F;

std::int16_t ClampSample(float v)
{
    const float clamped = core::Clamp(v, kMinSample16, kMaxSample16);
    return static_cast<std::int16_t>(core::RoundAwayFromZero(clamped));
}

void WriteStereoFrame(std::int16_t* dst, const std::array<float, 2>& frame)
{
    dst[0] = ClampSample(frame[0]);
    dst[1] = ClampSample(frame[1]);
}

void WriteStereoFrame(float* dst, const std::array<float, 2>& frame)
{
    dst[0] = core::Clamp(frame[0] * kInvSample16Scale, -1.0F, 1.0F);
    dst[1] = core::Clamp(frame[1] * kInvSample16Scale, -1.0F, 1.0F);
}

float CatmullRom(float y0, float y1, float y2, float y3, float t)
{
    constexpr float kHalf = 0.5F;
    constexpr float kOnePointFive = 1.5F;
    constexpr float kTwoPointFive = 2.5F;
    const float a0 = (-kHalf * y0) + (kOnePointFive * y1) - (kOnePointFive * y2) + (kHalf * y3);
    const float a1 = y0 - (kTwoPointFive * y1) + (2.0F * y2) - (kHalf * y3);
    const float a2 = (-kHalf * y0) + (kHalf * y2);
    return (((((a0 * t) + a1) * t) + a2) * t) + y1;
}

}

void AudioRingResampler::Configure(std::uint32_t dev_freq, std::uint32_t dev_frames)
{
    m_dev_freq = (dev_freq > 0U) ? dev_freq : kSourceRate;
    m_dev_frames = (dev_frames > 0U) ? dev_frames : kDefaultDevFrames;
    const auto dev_frames_at_44k = static_cast<std::uint32_t>(
        core::CeilDiv(static_cast<std::uint64_t>(m_dev_frames) * kSourceRate,
                      static_cast<std::uint64_t>(m_dev_freq)));
    const auto target =
        core::Clamp<std::uint32_t>(dev_frames_at_44k * 2U, kMinTargetFill, kMaxTargetFill);
    m_target_fill.store(target, std::memory_order_relaxed);
    m_base_step = static_cast<double>(kSourceRate) / static_cast<double>(m_dev_freq);
    m_hardware_period_ms =
        (static_cast<float>(m_dev_frames) * kMsPerSecondF) / static_cast<float>(m_dev_freq);

    m_write_pos.store(0U, std::memory_order_relaxed);
    m_read_pos.store(0U, std::memory_order_relaxed);
    m_ramp_epoch.store(0U, std::memory_order_relaxed);
    m_seen_ramp_epoch = 0U;
    m_last_drc_ratio.store(1.0F, std::memory_order_relaxed);
    m_underrun_count.store(0U, std::memory_order_relaxed);
    m_overflow_count.store(0U, std::memory_order_relaxed);
    m_ring.fill(0);
    m_hist = {};
    m_hist_primed = false;
    m_decim_factor = 0U;
    m_decim_count = 0U;
    m_decim_sum_l = 0;
    m_decim_sum_r = 0;
    m_frac = 0.0;
    m_ema_avail = static_cast<double>(target);
    m_pi_integral = 0.0;
    m_cur_gain = 0.0F;
    m_last_sample = {0.0F, 0.0F};
    m_fade_anchor = {0.0F, 0.0F};
    m_fade_out_rem = 0U;
    m_fade_in_rem = kFadeFrames;
    m_in_underrun = true;
}

void AudioRingResampler::SetLatencyTargetMs(int target_ms)
{
    constexpr int kMinLatencyMs = 20;
    constexpr int kMaxLatencyMs = 80;
    constexpr std::uint32_t kMinTargetCustom = 512U;
    constexpr std::uint32_t kMaxTargetCustom = 3072U;
    const int clamped_ms = core::Clamp(target_ms, kMinLatencyMs, kMaxLatencyMs);
    const float ring_ms = std::max(0.0F, static_cast<float>(clamped_ms) - m_hardware_period_ms);
    const auto desired =
        static_cast<std::uint32_t>((ring_ms * static_cast<float>(kSourceRate)) / kMsPerSecondF);
    const std::uint32_t target = core::Clamp(desired, kMinTargetCustom, kMaxTargetCustom);
    m_target_fill.store(target, std::memory_order_relaxed);
}

void AudioRingResampler::ArmSmoothRamp()
{
    m_ramp_epoch.fetch_add(1U, std::memory_order_release);
}

std::uint32_t AudioRingResampler::FillFrames() const
{
    const std::uint32_t w = m_write_pos.load(std::memory_order_acquire);
    const std::uint32_t r = m_read_pos.load(std::memory_order_acquire);
    return std::min(w - r, kRingFrames);
}

std::uint32_t AudioRingResampler::Push(const std::int16_t* src, std::uint32_t frames)
{
    const std::uint32_t w = m_write_pos.load(std::memory_order_relaxed);
    const std::uint32_t r = m_read_pos.load(std::memory_order_acquire);
    const std::uint32_t free_frames = kRingFrames - (w - r);
    const std::uint32_t count = std::min(frames, free_frames);
    if (count == 0U)
    {
        return 0U;
    }
    constexpr std::size_t kBytesPerFrame =
        static_cast<std::size_t>(kChannels) * sizeof(std::int16_t);
    const std::uint32_t first_idx = w & kRingMask;
    const std::uint32_t first_chunk = std::min(count, kRingFrames - first_idx);
    core::MemoryCopy(&m_ring[static_cast<std::size_t>(first_idx) * kChannels], src,
                     static_cast<std::size_t>(first_chunk) * kBytesPerFrame);
    const std::uint32_t second_chunk = count - first_chunk;
    if (second_chunk > 0U)
    {
        core::MemoryCopy(m_ring.data(), src + (static_cast<std::size_t>(first_chunk) * kChannels),
                         static_cast<std::size_t>(second_chunk) * kBytesPerFrame);
    }
    m_write_pos.store(w + count, std::memory_order_release);
    return count;
}

std::uint32_t AudioRingResampler::PushDecimated(const std::int16_t* src, std::uint32_t frames,
                                                unsigned factor)
{
    if (factor <= 1U)
    {
        m_decim_factor = 0U;
        m_decim_count = 0U;
        return Push(src, frames);
    }
    if (FillFrames() >= m_target_fill.load(std::memory_order_relaxed) + kFastForwardCapHeadroom)
    {
        return 0U;
    }
    if (factor != m_decim_factor)
    {
        m_decim_factor = factor;
        m_decim_count = 0U;
        m_decim_sum_l = 0;
        m_decim_sum_r = 0;
    }
    std::array<std::int16_t, kDecimateBatchFrames * kChannels> tmp{};
    std::uint32_t pushed = 0U;
    std::size_t batch = 0U;
    for (std::uint32_t i = 0U; i < frames; ++i)
    {
        const std::size_t pos = static_cast<std::size_t>(i) * kChannels;
        m_decim_sum_l += src[pos];
        m_decim_sum_r += src[pos + 1U];
        if (++m_decim_count < factor)
        {
            continue;
        }
        const auto div = static_cast<std::int32_t>(factor);
        tmp[batch * kChannels] = static_cast<std::int16_t>(m_decim_sum_l / div);
        tmp[(batch * kChannels) + 1U] = static_cast<std::int16_t>(m_decim_sum_r / div);
        m_decim_count = 0U;
        m_decim_sum_l = 0;
        m_decim_sum_r = 0;
        if (++batch == kDecimateBatchFrames)
        {
            pushed += Push(tmp.data(), static_cast<std::uint32_t>(batch));
            batch = 0U;
        }
    }
    if (batch > 0U)
    {
        pushed += Push(tmp.data(), static_cast<std::uint32_t>(batch));
    }
    return pushed;
}

AudioRingResampler::Frame AudioRingResampler::ReadRingFrame(std::uint32_t idx) const
{
    const std::size_t base = static_cast<std::size_t>(idx & kRingMask) * kChannels;
    return {static_cast<float>(m_ring[base]), static_cast<float>(m_ring[base + 1U])};
}

double AudioRingResampler::UpdateRateStep(std::uint32_t avail, bool active)
{
    const std::uint32_t target_fill = m_target_fill.load(std::memory_order_relaxed);
    if (!active)
    {
        m_ema_avail = static_cast<double>(target_fill);
        m_pi_integral = 0.0;
        m_last_drc_ratio.store(1.0F, std::memory_order_relaxed);
        return m_base_step;
    }
    m_ema_avail += kAvailEmaAlpha * (static_cast<double>(avail) - m_ema_avail);
    const double diff = m_ema_avail - static_cast<double>(target_fill);
    if (std::fabs(diff) <= kRateDeadbandFrames)
    {
        m_pi_integral *= (1.0 - kAvailEmaAlpha);
        const double skew = core::Clamp(m_pi_integral, -kMaxRateSkew, kMaxRateSkew);
        m_last_drc_ratio.store(static_cast<float>(1.0 + skew), std::memory_order_relaxed);
        return m_base_step * (1.0 + skew);
    }
    const double adjusted =
        diff > 0.0 ? (diff - kRateDeadbandFrames) : (diff + kRateDeadbandFrames);
    const double error = core::Clamp(adjusted / static_cast<double>(target_fill), -1.0, 1.0);
    m_pi_integral = core::Clamp(m_pi_integral + (kPiKi * error), -kMaxIntegral, kMaxIntegral);
    const double skew = core::Clamp((kPiKp * error) + m_pi_integral, -kMaxRateSkew, kMaxRateSkew);
    m_last_drc_ratio.store(static_cast<float>(1.0 + skew), std::memory_order_relaxed);
    return m_base_step * (1.0 + skew);
}

AudioRingResampler::Frame AudioRingResampler::NextGainScaled(float left, float right,
                                                             float target_gain)
{
    m_cur_gain = core::MoveTowards(m_cur_gain, target_gain, kGainStep);
    m_last_sample[0] = left;
    m_last_sample[1] = right;
    return {left * m_cur_gain, right * m_cur_gain};
}

AudioRingResampler::Frame AudioRingResampler::NextUnderrunFrame(float target_gain)
{
    if (m_fade_out_rem > 0U)
    {
        const float factor =
            static_cast<float>(m_fade_out_rem - 1U) / static_cast<float>(kFadeFrames);
        --m_fade_out_rem;
        return NextGainScaled(m_fade_anchor[0] * factor, m_fade_anchor[1] * factor, target_gain);
    }
    m_last_sample = {0.0F, 0.0F};
    return NextGainScaled(0.0F, 0.0F, target_gain);
}

template <typename SampleT>
void AudioRingResampler::EmitOverflowCrossfade(SampleT* dst, std::uint32_t& r, std::uint32_t skip,
                                               float target_gain)
{
    for (std::uint32_t i = 0U; i < kFadeFrames; ++i)
    {
        const float t = static_cast<float>(i + 1U) / static_cast<float>(kFadeFrames);
        const float inv = 1.0F - t;
        const Frame old_f = ReadRingFrame(r + i);
        const Frame new_f = ReadRingFrame(r + skip + i);
        const float left = (old_f[0] * inv) + (new_f[0] * t);
        const float right = (old_f[1] * inv) + (new_f[1] * t);
        WriteStereoFrame(&dst[static_cast<std::size_t>(i) * kChannels],
                         NextGainScaled(left, right, target_gain));
    }
    r += skip + kFadeFrames;
    m_hist_primed = false;
    m_frac = 0.0;
    m_in_underrun = false;
    m_fade_in_rem = 0U;
    m_fade_out_rem = 0U;
}

void AudioRingResampler::EnterUnderrun(bool paused)
{
    if (!m_in_underrun)
    {
        m_in_underrun = true;
        m_fade_anchor = m_last_sample;
        m_fade_out_rem = kFadeFrames;
        m_hist_primed = false;
        m_frac = 0.0;
        if (!paused)
        {
            m_underrun_count.fetch_add(1U, std::memory_order_relaxed);
        }
    }
}

AudioRingResampler::Frame AudioRingResampler::NextResampledFrame(std::uint32_t w, std::uint32_t& r,
                                                                 bool paused, float target_gain,
                                                                 double step)
{
    const std::uint32_t avail = w - r;
    const std::uint32_t refill_threshold =
        (m_target_fill.load(std::memory_order_relaxed) * kRefillNum) / kRefillDen;
    const bool waiting_refill = m_in_underrun && avail < refill_threshold;
    const bool need_prime = !m_hist_primed && avail < kHermiteTaps;
    const bool need_step = m_hist_primed && m_frac >= 1.0 && avail == 0U;
    if (paused || waiting_refill || need_prime || need_step)
    {
        EnterUnderrun(paused);
        return NextUnderrunFrame(target_gain);
    }
    if (m_in_underrun)
    {
        m_in_underrun = false;
        m_fade_anchor = m_last_sample;
        m_fade_in_rem = kFadeFrames;
        m_fade_out_rem = 0U;
    }
    if (!m_hist_primed)
    {
        for (std::size_t k = 0U; k < kHermiteTaps; ++k)
        {
            m_hist[k] = ReadRingFrame(r++);
        }
        m_frac = 0.0;
        m_hist_primed = true;
    }
    while (m_frac >= 1.0 && r != w)
    {
        m_hist[0] = m_hist[1];
        m_hist[1] = m_hist[2];
        m_hist[2] = m_hist[kHistLast];
        m_hist[kHistLast] = ReadRingFrame(r++);
        m_frac -= 1.0;
    }
    const auto t = static_cast<float>(m_frac);
    float left = CatmullRom(m_hist[0][0], m_hist[1][0], m_hist[2][0], m_hist[kHistLast][0], t);
    float right = CatmullRom(m_hist[0][1], m_hist[1][1], m_hist[2][1], m_hist[kHistLast][1], t);
    if (m_fade_in_rem > 0U)
    {
        const float alpha =
            static_cast<float>(kFadeFrames - m_fade_in_rem + 1U) / static_cast<float>(kFadeFrames);
        const float inv = 1.0F - alpha;
        left = (m_fade_anchor[0] * inv) + (left * alpha);
        right = (m_fade_anchor[1] * inv) + (right * alpha);
        --m_fade_in_rem;
    }
    m_frac += step;
    return NextGainScaled(left, right, target_gain);
}

template <typename SampleT>
void AudioRingResampler::PullImpl(SampleT* dst, std::uint32_t out_frames, bool paused,
                                  float target_gain)
{
    if (out_frames == 0U)
    {
        return;
    }
    const std::uint32_t epoch = m_ramp_epoch.load(std::memory_order_acquire);
    if (epoch != m_seen_ramp_epoch)
    {
        m_seen_ramp_epoch = epoch;
        m_fade_anchor = m_last_sample;
        m_fade_in_rem = kFadeFrames;
    }
    const std::uint32_t w = m_write_pos.load(std::memory_order_acquire);
    std::uint32_t r = m_read_pos.load(std::memory_order_relaxed);
    const std::uint32_t avail = w - r;
    const double step = UpdateRateStep(avail, !paused && !m_in_underrun && avail > 0U);

    std::uint32_t produced = 0U;
    const std::uint32_t target_fill = m_target_fill.load(std::memory_order_relaxed);
    const std::uint32_t high_water = target_fill + kHighWaterHeadroom;
    if (!paused && avail > high_water && out_frames >= kFadeFrames)
    {
        const std::uint32_t skip = avail - target_fill;
        if (skip + kFadeFrames <= avail)
        {
            m_overflow_count.fetch_add(1U, std::memory_order_relaxed);
            EmitOverflowCrossfade(dst, r, skip, target_gain);
            produced = kFadeFrames;
        }
    }
    for (; produced < out_frames; ++produced)
    {
        WriteStereoFrame(&dst[static_cast<std::size_t>(produced) * kChannels],
                         NextResampledFrame(w, r, paused, target_gain, step));
    }
    m_read_pos.store(r, std::memory_order_release);
}

void AudioRingResampler::Pull(std::int16_t* dst, std::uint32_t out_frames, bool paused,
                              float target_gain)
{
    PullImpl(dst, out_frames, paused, target_gain);
}

void AudioRingResampler::PullFloat(float* dst, std::uint32_t out_frames, bool paused,
                                   float target_gain)
{
    PullImpl(dst, out_frames, paused, target_gain);
}

ResamplerStats AudioRingResampler::Stats() const
{
    const std::uint32_t avail = FillFrames();
    const float fill_ms =
        (static_cast<float>(avail) * kMsPerSecondF) / static_cast<float>(kSourceRate);
    return ResamplerStats{
        .ring_fill_ms = fill_ms,
        .ring_fill_pct =
            (static_cast<float>(avail) * kPercentScale) / static_cast<float>(kRingFrames),
        .hardware_period_ms = m_hardware_period_ms,
        .total_latency_ms = fill_ms + m_hardware_period_ms,
        .drc_ratio = m_last_drc_ratio.load(std::memory_order_relaxed),
        .underruns = m_underrun_count.load(std::memory_order_relaxed),
        .overflows = m_overflow_count.load(std::memory_order_relaxed),
    };
}

}
