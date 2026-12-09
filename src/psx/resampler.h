#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>

namespace psx
{

struct ResamplerStats
{
    float ring_fill_ms = 0.0F;
    float ring_fill_pct = 0.0F;
    float hardware_period_ms = 0.0F;
    float total_latency_ms = 0.0F;
    float drc_ratio = 1.0F;
    std::uint32_t underruns = 0U;
    std::uint32_t overflows = 0U;
};

class AudioRingResampler
{
public:
    static constexpr std::uint32_t kRingFrames = 8192U;
    static constexpr std::uint32_t kRingMask = kRingFrames - 1U;
    static constexpr std::uint32_t kChannels = 2U;
    static constexpr std::uint32_t kFadeFrames = 64U;
    static constexpr std::uint32_t kSourceRate = 44100U;
    static constexpr std::uint32_t kHighWaterHeadroom = 1470U;
    static constexpr std::size_t kCacheLine = 64U;

    void Configure(std::uint32_t dev_freq, std::uint32_t dev_frames);
    void SetLatencyTargetMs(int target_ms);
    void ArmSmoothRamp();

    std::uint32_t Push(const std::int16_t* src, std::uint32_t frames);
    std::uint32_t PushDecimated(const std::int16_t* src, std::uint32_t frames, unsigned factor);
    void Pull(std::int16_t* dst, std::uint32_t out_frames, bool paused, float target_gain);
    void PullFloat(float* dst, std::uint32_t out_frames, bool paused, float target_gain);

    [[nodiscard]] std::uint32_t FillFrames() const;

    [[nodiscard]] std::uint32_t TargetFillFrames() const
    {
        return m_target_fill.load(std::memory_order_relaxed);
    }

    [[nodiscard]] std::uint32_t HighWaterFrames() const
    {
        return TargetFillFrames() + kHighWaterHeadroom;
    }

    [[nodiscard]] std::uint32_t DeviceFreq() const { return m_dev_freq; }

    [[nodiscard]] std::uint32_t DeviceFrames() const { return m_dev_frames; }

    [[nodiscard]] ResamplerStats Stats() const;

private:
    using Frame = std::array<float, kChannels>;

    [[nodiscard]] Frame ReadRingFrame(std::uint32_t idx) const;
    [[nodiscard]] double UpdateRateStep(std::uint32_t avail, bool active);
    [[nodiscard]] Frame NextGainScaled(float left, float right, float target_gain);
    [[nodiscard]] Frame NextUnderrunFrame(float target_gain);
    [[nodiscard]] Frame NextResampledFrame(std::uint32_t w, std::uint32_t& r, bool paused,
                                           float target_gain, double step);
    void EnterUnderrun(bool paused);
    template <typename SampleT>
    void EmitOverflowCrossfade(SampleT* dst, std::uint32_t& r, std::uint32_t skip,
                               float target_gain);
    template <typename SampleT>
    void PullImpl(SampleT* dst, std::uint32_t out_frames, bool paused, float target_gain);

    std::uint32_t m_dev_freq = kSourceRate;
    std::uint32_t m_dev_frames = 512U;
    std::atomic<std::uint32_t> m_target_fill{1024U};
    double m_base_step = 1.0;
    float m_hardware_period_ms = 0.0F;

    std::atomic<std::uint32_t> m_ramp_epoch{0U};
    std::atomic<float> m_last_drc_ratio{1.0F};
    std::atomic<std::uint32_t> m_underrun_count{0U};
    std::atomic<std::uint32_t> m_overflow_count{0U};

    alignas(kCacheLine) std::atomic<std::uint32_t> m_write_pos{0U};
    alignas(kCacheLine) std::atomic<std::uint32_t> m_read_pos{0U};

    std::array<std::int16_t, static_cast<std::size_t>(kRingFrames) * kChannels> m_ring{};

    std::array<Frame, 4> m_hist{};
    bool m_hist_primed = false;
    unsigned m_decim_factor = 0U;
    unsigned m_decim_count = 0U;
    std::int32_t m_decim_sum_l = 0;
    std::int32_t m_decim_sum_r = 0;
    double m_frac = 0.0;
    double m_ema_avail = 1024.0;
    double m_pi_integral = 0.0;
    float m_cur_gain = 0.0F;
    Frame m_last_sample{};
    Frame m_fade_anchor{};
    std::uint32_t m_fade_out_rem = 0U;
    std::uint32_t m_fade_in_rem = 0U;
    std::uint32_t m_seen_ramp_epoch = 0U;
    bool m_in_underrun = true;
};

}
