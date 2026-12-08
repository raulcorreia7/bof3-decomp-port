#include "psx/audio.h"
#include "psx/backend.h"

#include "core/log.h"
#include <SDL3/SDL_audio.h>
#include <SDL3/SDL_error.h>
#include <SDL3/SDL_hints.h>
#include <SDL3/SDL_init.h>
#include <psyz/spu.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <utility>

namespace
{
constexpr int kChannels = 2;
constexpr int kBytesPerFrame = kChannels * static_cast<int>(sizeof(std::int16_t));
constexpr std::uint64_t kSampleRate = PSYZ_SPU_SAMPLE_RATE;
constexpr std::uint64_t kNtscRateNum = 60000;
constexpr std::uint64_t kNtscRateDen = 1001;
constexpr std::uint64_t kPalRateNum = 50;
constexpr std::uint64_t kPalRateDen = 1;
constexpr int kChunkFrames = 1024;
constexpr std::size_t kCacheLine = 64U;

constexpr std::uint32_t kRingFrames = 16384U;
constexpr std::uint32_t kRingMask = kRingFrames - 1U;
constexpr std::uint32_t kTargetFillFrames = 1536U;
constexpr std::uint32_t kRefillThresholdFrames = 1102U;
constexpr std::uint32_t kHighWaterFrames = 2940U;
constexpr std::uint32_t kFadeFrames = 128U;
constexpr int kPullChunkFrames = 512;

constexpr float kMaxRateSkew = 0.012F;
constexpr float kRateDeadbandFrames = 220.0F;
constexpr float kRateRatioStepMin = 0.0005F;
constexpr float kAvailEmaAlpha = 0.12F;
constexpr float kPiKp = 0.015F;
constexpr float kGainStep = 1.0F / static_cast<float>(kFadeFrames);
constexpr float kMinSample16 = -32768.0F;
constexpr float kMaxSample16 = 32767.0F;
constexpr float kMsPerSecondF = 1000.0F;
constexpr float kPercentScale = 100.0F;

// NOLINTBEGIN(readability-identifier-naming)
extern "C" unsigned Psyz_SpuActiveVoiceCount(void);

// NOLINTEND(readability-identifier-naming)

struct SpscAudioState
{
    SDL_AudioStream* stream = nullptr;
    psx::AudioTapFn tap = nullptr;
    void* tap_userdata = nullptr;
    bool initialized = false;
    std::uint64_t rate_remainder = 0;

    std::atomic<float> volume{1.0F};
    std::atomic<bool> muted{false};
    std::atomic<bool> paused{false};
    std::atomic<bool> ramp_requested{false};
    std::atomic<float> last_drc_ratio{1.0F};
    std::atomic<std::uint32_t> underrun_count{0U};
    std::atomic<std::uint32_t> overflow_count{0U};

    alignas(kCacheLine) std::atomic<std::uint32_t> write_pos{0U};
    alignas(kCacheLine) std::atomic<std::uint32_t> read_pos{0U};

    std::array<std::int16_t, static_cast<std::size_t>(kRingFrames) * kChannels> ring{};

    // Audio-thread-only consumer state.
    float cur_gain = 0.0F;
    float ema_avail = static_cast<float>(kTargetFillFrames);
    float applied_drc_ratio = 1.0F;
    std::array<float, kChannels> last_sample{};
    std::array<float, kChannels> fade_anchor{};
    std::uint32_t fade_out_rem = 0U;
    std::uint32_t fade_in_rem = 0U;
    bool in_underrun = true;
};

SpscAudioState s_audio;

std::int16_t ClampSample(float v)
{
    return static_cast<std::int16_t>(std::lround(std::clamp(v, kMinSample16, kMaxSample16)));
}

int FramesForOneVBlank()
{
    const bool pal = psx::IsPalVideoMode();
    const std::uint64_t rate_num = pal ? kPalRateNum : kNtscRateNum;
    const std::uint64_t rate_den = pal ? kPalRateDen : kNtscRateDen;
    const std::uint64_t total = (kSampleRate * rate_den) + s_audio.rate_remainder;
    const std::uint64_t frames = total / rate_num;
    s_audio.rate_remainder = total % rate_num;
    return static_cast<int>(frames);
}

void PushRingFrames(const std::int16_t* src, std::uint32_t frames)
{
    const std::uint32_t w = s_audio.write_pos.load(std::memory_order_relaxed);
    const std::uint32_t r = s_audio.read_pos.load(std::memory_order_acquire);
    const std::uint32_t free_frames = kRingFrames - (w - r);
    const std::uint32_t count = std::min(frames, free_frames);
    if (count == 0U)
    {
        return;
    }
    const std::uint32_t first_idx = w & kRingMask;
    const std::uint32_t first_chunk = std::min(count, kRingFrames - first_idx);
    std::memcpy(&s_audio.ring[static_cast<std::size_t>(first_idx) * kChannels], src,
                static_cast<std::size_t>(first_chunk) * static_cast<std::size_t>(kBytesPerFrame));
    const std::uint32_t second_chunk = count - first_chunk;
    if (second_chunk > 0U)
    {
        std::memcpy(s_audio.ring.data(), src + (static_cast<std::size_t>(first_chunk) * kChannels),
                    static_cast<std::size_t>(second_chunk) *
                        static_cast<std::size_t>(kBytesPerFrame));
    }
    s_audio.write_pos.store(w + count, std::memory_order_release);
}

void ApplyStreamRate(SDL_AudioStream* stream, float ratio)
{
    if (std::fabs(ratio - s_audio.applied_drc_ratio) < kRateRatioStepMin)
    {
        return;
    }
    s_audio.applied_drc_ratio = ratio;
    s_audio.last_drc_ratio.store(ratio, std::memory_order_relaxed);
    SDL_SetAudioStreamFrequencyRatio(stream, ratio);
}

void UpdateRateControl(SDL_AudioStream* stream, std::uint32_t avail, bool active)
{
    if (!active)
    {
        s_audio.ema_avail = static_cast<float>(kTargetFillFrames);
        ApplyStreamRate(stream, 1.0F);
        return;
    }
    s_audio.ema_avail += kAvailEmaAlpha * (static_cast<float>(avail) - s_audio.ema_avail);
    const float diff = s_audio.ema_avail - static_cast<float>(kTargetFillFrames);
    if (std::fabs(diff) <= kRateDeadbandFrames)
    {
        ApplyStreamRate(stream, 1.0F);
        return;
    }
    const float adjusted =
        diff > 0.0F ? (diff - kRateDeadbandFrames) : (diff + kRateDeadbandFrames);
    const float error = std::clamp(adjusted / static_cast<float>(kTargetFillFrames), -1.0F, 1.0F);
    const float skew = std::clamp(kPiKp * error, -kMaxRateSkew, kMaxRateSkew);
    ApplyStreamRate(stream, 1.0F + skew);
}

void EmitGainScaled(std::int16_t* dst, float left, float right, float target_gain)
{
    s_audio.cur_gain += std::clamp(target_gain - s_audio.cur_gain, -kGainStep, kGainStep);
    s_audio.last_sample[0] = left;
    s_audio.last_sample[1] = right;
    dst[0] = ClampSample(left * s_audio.cur_gain);
    dst[1] = ClampSample(right * s_audio.cur_gain);
}

void EmitUnderrunFrame(std::int16_t* dst, float target_gain)
{
    if (s_audio.fade_out_rem > 0U)
    {
        const float factor =
            static_cast<float>(s_audio.fade_out_rem - 1U) / static_cast<float>(kFadeFrames);
        --s_audio.fade_out_rem;
        EmitGainScaled(dst, s_audio.fade_anchor[0] * factor, s_audio.fade_anchor[1] * factor,
                       target_gain);
        return;
    }
    s_audio.last_sample = {0.0F, 0.0F};
    EmitGainScaled(dst, 0.0F, 0.0F, target_gain);
}

void EmitRingFrame(std::int16_t* dst, std::uint32_t idx, float target_gain)
{
    const std::size_t base = static_cast<std::size_t>(idx & kRingMask) * kChannels;
    auto left = static_cast<float>(s_audio.ring[base]);
    auto right = static_cast<float>(s_audio.ring[base + 1U]);
    if (s_audio.fade_in_rem > 0U)
    {
        const float alpha = static_cast<float>(kFadeFrames - s_audio.fade_in_rem + 1U) /
                            static_cast<float>(kFadeFrames);
        const float inv = 1.0F - alpha;
        left = (s_audio.fade_anchor[0] * inv) + (left * alpha);
        right = (s_audio.fade_anchor[1] * inv) + (right * alpha);
        --s_audio.fade_in_rem;
    }
    EmitGainScaled(dst, left, right, target_gain);
}

void EmitOverflowCrossfade(SDL_AudioStream* stream, std::uint32_t& r, std::uint32_t skip,
                           float target_gain)
{
    std::array<std::int16_t, static_cast<std::size_t>(kFadeFrames) * kChannels> out{};
    for (std::uint32_t i = 0U; i < kFadeFrames; ++i)
    {
        const float t = static_cast<float>(i + 1U) / static_cast<float>(kFadeFrames);
        const float inv = 1.0F - t;
        const std::size_t old_base = static_cast<std::size_t>((r + i) & kRingMask) * kChannels;
        const std::size_t new_base =
            static_cast<std::size_t>((r + skip + i) & kRingMask) * kChannels;
        const float left = (static_cast<float>(s_audio.ring[old_base]) * inv) +
                           (static_cast<float>(s_audio.ring[new_base]) * t);
        const float right = (static_cast<float>(s_audio.ring[old_base + 1U]) * inv) +
                            (static_cast<float>(s_audio.ring[new_base + 1U]) * t);
        EmitGainScaled(&out[static_cast<std::size_t>(i) * kChannels], left, right, target_gain);
    }
    r += skip + kFadeFrames;
    s_audio.in_underrun = false;
    s_audio.fade_in_rem = 0U;
    s_audio.fade_out_rem = 0U;
    SDL_PutAudioStreamData(stream, out.data(), static_cast<int>(kFadeFrames) * kBytesPerFrame);
}

void EmitNextFrame(std::int16_t* dst, std::uint32_t w, std::uint32_t& r, bool paused,
                   float target_gain)
{
    const std::uint32_t avail = w - r;
    const bool waiting_refill = s_audio.in_underrun && avail < kRefillThresholdFrames;
    if (paused || avail == 0U || waiting_refill)
    {
        if (!s_audio.in_underrun)
        {
            s_audio.in_underrun = true;
            s_audio.fade_anchor = s_audio.last_sample;
            s_audio.fade_out_rem = kFadeFrames;
            if (!paused)
            {
                s_audio.underrun_count.fetch_add(1U, std::memory_order_relaxed);
            }
        }
        EmitUnderrunFrame(dst, target_gain);
        return;
    }
    if (s_audio.in_underrun)
    {
        s_audio.in_underrun = false;
        s_audio.fade_anchor = s_audio.last_sample;
        s_audio.fade_in_rem = kFadeFrames;
        s_audio.fade_out_rem = 0U;
    }
    EmitRingFrame(dst, r, target_gain);
    ++r;
}

void PullAudioChunk(SDL_AudioStream* stream, int frames, std::uint32_t w, std::uint32_t& r,
                    bool paused, float target_gain)
{
    std::array<std::int16_t, static_cast<std::size_t>(kPullChunkFrames) * kChannels> out{};
    for (int i = 0; i < frames; ++i)
    {
        EmitNextFrame(&out[static_cast<std::size_t>(i) * kChannels], w, r, paused, target_gain);
    }
    SDL_PutAudioStreamData(stream, out.data(), frames * kBytesPerFrame);
}

void SDLCALL AudioPullCallback([[maybe_unused]] void* userdata, SDL_AudioStream* stream,
                               int additional_amount, [[maybe_unused]] int total_amount)
{
    if (additional_amount <= 0)
    {
        return;
    }
    int frames_needed = (additional_amount + kBytesPerFrame - 1) / kBytesPerFrame;
    const bool paused = s_audio.paused.load(std::memory_order_acquire);
    const bool muted = s_audio.muted.load(std::memory_order_acquire);
    const float target_gain =
        (paused || muted) ? 0.0F : s_audio.volume.load(std::memory_order_acquire);
    if (s_audio.ramp_requested.exchange(false, std::memory_order_acq_rel))
    {
        s_audio.fade_anchor = s_audio.last_sample;
        s_audio.fade_in_rem = kFadeFrames;
    }

    const std::uint32_t w = s_audio.write_pos.load(std::memory_order_acquire);
    std::uint32_t r = s_audio.read_pos.load(std::memory_order_relaxed);
    const std::uint32_t avail = w - r;
    UpdateRateControl(stream, avail, !paused && !s_audio.in_underrun && avail > 0U);

    if (!paused && avail > kHighWaterFrames && std::cmp_greater_equal(frames_needed, kFadeFrames))
    {
        const std::uint32_t skip = avail - kTargetFillFrames;
        if (skip + kFadeFrames <= avail)
        {
            s_audio.overflow_count.fetch_add(1U, std::memory_order_relaxed);
            EmitOverflowCrossfade(stream, r, skip, target_gain);
            frames_needed -= static_cast<int>(kFadeFrames);
        }
    }

    while (frames_needed > 0)
    {
        const int batch = std::min(frames_needed, kPullChunkFrames);
        PullAudioChunk(stream, batch, w, r, paused, target_gain);
        frames_needed -= batch;
    }
    s_audio.read_pos.store(r, std::memory_order_release);
}

}

namespace psx
{

void SetAudioTap(AudioTapFn tap, void* userdata)
{
    s_audio.tap = tap;
    s_audio.tap_userdata = userdata;
}

void ArmAudioSmoothRamp()
{
    s_audio.ramp_requested.store(true, std::memory_order_release);
}

void PumpAudioVBlank()
{
    const bool paused = s_audio.paused.load(std::memory_order_acquire);
    const bool live_active = s_audio.stream != nullptr && !paused;
    if (!live_active && s_audio.tap == nullptr)
    {
        return;
    }
    int remaining = FramesForOneVBlank();
    std::array<std::int16_t,
               static_cast<std::size_t>(kChunkFrames) * static_cast<std::size_t>(kChannels)>
        buffer{};
    const bool muted = s_audio.muted.load(std::memory_order_acquire);
    while (remaining > 0)
    {
        const int frames = std::min(kChunkFrames, remaining);
        Psyz_SpuPullSamples(buffer.data(), frames);
        if (s_audio.tap != nullptr)
        {
            s_audio.tap(buffer.data(), frames, s_audio.tap_userdata);
        }
        if (live_active)
        {
            const std::uint32_t w = s_audio.write_pos.load(std::memory_order_relaxed);
            const std::uint32_t r = s_audio.read_pos.load(std::memory_order_acquire);
            if (!muted || (w - r) < kTargetFillFrames)
            {
                PushRingFrames(buffer.data(), static_cast<std::uint32_t>(frames));
            }
        }
        remaining -= frames;
    }
}

void SetAudioVolume(float volume)
{
    s_audio.volume.store(std::clamp(volume, 0.0F, 1.0F), std::memory_order_release);
}

void SetAudioMuted(bool muted)
{
    s_audio.muted.store(muted, std::memory_order_release);
}

void SetAudioPaused(bool paused)
{
    const bool prev = s_audio.paused.exchange(paused, std::memory_order_acq_rel);
    if (prev && !paused)
    {
        s_audio.ramp_requested.store(true, std::memory_order_release);
    }
}

bool IsAudioPaused()
{
    return s_audio.paused.load(std::memory_order_acquire);
}

AudioStats GetAudioStats()
{
    const std::uint32_t w = s_audio.write_pos.load(std::memory_order_acquire);
    const std::uint32_t r = s_audio.read_pos.load(std::memory_order_acquire);
    const std::uint32_t avail = std::min(w - r, kRingFrames);
    return AudioStats{
        .ring_fill_ms =
            (static_cast<float>(avail) * kMsPerSecondF) / static_cast<float>(kSampleRate),
        .ring_fill_pct =
            (static_cast<float>(avail) * kPercentScale) / static_cast<float>(kRingFrames),
        .drc_ratio = s_audio.last_drc_ratio.load(std::memory_order_relaxed),
        .underruns = s_audio.underrun_count.load(std::memory_order_relaxed),
        .overflows = s_audio.overflow_count.load(std::memory_order_relaxed),
        .active_voices = static_cast<std::uint32_t>(Psyz_SpuActiveVoiceCount()),
    };
}

}

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    int Psyz_AudioInit(void)
    {
        if (s_audio.initialized)
        {
            return 0;
        }
        Psyz_SpuInit();
        if (!SDL_WasInit(SDL_INIT_AUDIO) && !SDL_InitSubSystem(SDL_INIT_AUDIO))
        {
            core::Log::Error("audio", "failed to init SDL audio: {}", SDL_GetError());
            return -1;
        }
        s_audio.write_pos.store(0U, std::memory_order_relaxed);
        s_audio.read_pos.store(0U, std::memory_order_relaxed);
        s_audio.cur_gain = 0.0F;
        s_audio.ema_avail = static_cast<float>(kTargetFillFrames);
        s_audio.applied_drc_ratio = 1.0F;
        s_audio.last_sample = {0.0F, 0.0F};
        s_audio.fade_anchor = {0.0F, 0.0F};
        s_audio.fade_out_rem = 0U;
        s_audio.fade_in_rem = kFadeFrames;
        s_audio.in_underrun = true;

        SDL_SetHint(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES, "512");
        const SDL_AudioSpec spec{
            .format = SDL_AUDIO_S16,
            .channels = kChannels,
            .freq = static_cast<int>(kSampleRate),
        };
        s_audio.stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec,
                                                   AudioPullCallback, &s_audio);
        if (s_audio.stream == nullptr)
        {
            core::Log::Error("audio", "failed to open SDL audio stream: {}", SDL_GetError());
            return -1;
        }
        if (!SDL_ResumeAudioStreamDevice(s_audio.stream))
        {
            core::Log::Warn("audio", "failed to resume SDL audio device: {}", SDL_GetError());
        }
        s_audio.rate_remainder = 0;
        s_audio.initialized = true;
        return 0;
    }

    void Psyz_AudioDestroy(void)
    {
        if (s_audio.stream != nullptr)
        {
            SDL_DestroyAudioStream(s_audio.stream);
            s_audio.stream = nullptr;
        }
        s_audio.initialized = false;
    }

    void Psyz_AudioLock(void) {}

    void Psyz_AudioUnlock(void) {}

    void Psyz_AudioPause(void)
    {
        psx::SetAudioPaused(true);
    }

    void Psyz_AudioUnpause(void)
    {
        psx::SetAudioPaused(false);
    }

    int Psyz_AudioIsPaused(void)
    {
        return psx::IsAudioPaused() ? 1 : 0;
    }
}
// NOLINTEND(readability-identifier-naming)
