#include "base/log.h"
#include "psx/audio.h"
#include "psx/backend.h"

#include <SDL3/SDL_audio.h>
#include <SDL3/SDL_error.h>
#include <SDL3/SDL_init.h>
#include <psyz/spu.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>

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
constexpr int kTargetQueuedMs = 60;
constexpr int kMaxQueuedMs = 220;
constexpr std::uint64_t kMsPerSecond = 1000;
constexpr int kTargetQueuedBytes =
    static_cast<int>(kSampleRate * kTargetQueuedMs / kMsPerSecond) * kBytesPerFrame;
constexpr int kMaxQueuedBytes =
    static_cast<int>(kSampleRate * kMaxQueuedMs / kMsPerSecond) * kBytesPerFrame;
constexpr float kMaxRateSkew = 0.005F;
constexpr int kRampFrames = 256;

struct LiveAudioState
{
    SDL_AudioStream* stream = nullptr;
    SDL_AudioDeviceID device = 0;
    bof3::AudioTapFn tap = nullptr;
    void* tap_userdata = nullptr;
    bool initialized = false;
    std::uint64_t rate_remainder = 0;
    std::atomic<int> ramp_remaining{0};
    std::array<float, kChannels> last_output{};
};

LiveAudioState s_audio;

void ApplyPostmixRamp(LiveAudioState& state, float* buffer, int frames, int channels, int remaining)
{
    const int span = std::min(frames, remaining);
    for (int i = 0; i < span; ++i)
    {
        const float alpha =
            static_cast<float>(kRampFrames - remaining + i + 1) / static_cast<float>(kRampFrames);
        const float fade = 1.0F - alpha;
        for (int c = 0; c < channels; ++c)
        {
            const float prev =
                c < kChannels ? state.last_output[static_cast<std::size_t>(c)] : 0.0F;
            float& sample = buffer[(i * channels) + c];
            sample = (prev * fade) + (sample * alpha);
        }
    }
    const int left = remaining - span;
    if (left > 0)
    {
        state.ramp_remaining.store(left, std::memory_order_release);
    }
}

void SDLCALL PostmixSmooth(void* userdata, const SDL_AudioSpec* spec, float* buffer, int buflen)
{
    auto* state = static_cast<LiveAudioState*>(userdata);
    if (state == nullptr || spec == nullptr || buffer == nullptr || buflen <= 0 ||
        spec->channels <= 0)
    {
        return;
    }
    const int channels = spec->channels;
    const int frames = buflen / (channels * static_cast<int>(sizeof(float)));
    if (frames <= 0)
    {
        return;
    }
    if (const int remaining = state->ramp_remaining.exchange(0, std::memory_order_acq_rel);
        remaining > 0)
    {
        ApplyPostmixRamp(*state, buffer, frames, channels, remaining);
    }
    const int last_base = (frames - 1) * channels;
    for (int c = 0; c < std::min(channels, kChannels); ++c)
    {
        state->last_output[static_cast<std::size_t>(c)] = buffer[last_base + c];
    }
}

void ArmRamp()
{
    s_audio.ramp_remaining.store(kRampFrames, std::memory_order_release);
}

int FramesForOneVBlank()
{
    const bool pal = bof3::IsPalVideoMode();
    const std::uint64_t rate_num = pal ? kPalRateNum : kNtscRateNum;
    const std::uint64_t rate_den = pal ? kPalRateDen : kNtscRateDen;
    const std::uint64_t total = (kSampleRate * rate_den) + s_audio.rate_remainder;
    const std::uint64_t frames = total / rate_num;
    s_audio.rate_remainder = total % rate_num;
    return static_cast<int>(frames);
}

void UpdateDynamicRateControl()
{
    if (s_audio.stream == nullptr || SDL_AudioStreamDevicePaused(s_audio.stream))
    {
        return;
    }
    const int queued = SDL_GetAudioStreamQueued(s_audio.stream);
    if (queued > kMaxQueuedBytes)
    {
        ArmRamp();
        SDL_ClearAudioStream(s_audio.stream);
        SDL_SetAudioStreamFrequencyRatio(s_audio.stream, 1.0F);
        return;
    }
    const float error =
        static_cast<float>(queued - kTargetQueuedBytes) / static_cast<float>(kTargetQueuedBytes);
    const float clamped = std::clamp(error, -1.0F, 1.0F);
    SDL_SetAudioStreamFrequencyRatio(s_audio.stream, 1.0F + (clamped * kMaxRateSkew));
}

}

namespace bof3
{

void SetAudioTap(AudioTapFn tap, void* userdata)
{
    s_audio.tap = tap;
    s_audio.tap_userdata = userdata;
}

void PumpAudioVBlank()
{
    const bool live_active =
        s_audio.stream != nullptr && !SDL_AudioStreamDevicePaused(s_audio.stream);
    if (!live_active && s_audio.tap == nullptr)
    {
        return;
    }
    int remaining = FramesForOneVBlank();
    std::array<std::int16_t,
               static_cast<std::size_t>(kChunkFrames) * static_cast<std::size_t>(kChannels)>
        buffer{};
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
            SDL_PutAudioStreamData(s_audio.stream, buffer.data(), frames * kBytesPerFrame);
        }
        remaining -= frames;
    }
    if (live_active)
    {
        UpdateDynamicRateControl();
    }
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
            bof3::Log::Error("audio", "failed to init SDL audio: {}", SDL_GetError());
            return -1;
        }
        const SDL_AudioSpec spec{
            .format = SDL_AUDIO_S16,
            .channels = kChannels,
            .freq = static_cast<int>(kSampleRate),
        };
        s_audio.stream =
            SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);
        if (s_audio.stream == nullptr)
        {
            bof3::Log::Error("audio", "failed to open SDL audio stream: {}", SDL_GetError());
            return -1;
        }
        s_audio.device = SDL_GetAudioStreamDevice(s_audio.stream);
        SDL_SetAudioStreamGain(s_audio.stream, 1.0F);
        SDL_SetAudioPostmixCallback(s_audio.device, PostmixSmooth, &s_audio);
        ArmRamp();
        if (!SDL_ResumeAudioStreamDevice(s_audio.stream))
        {
            bof3::Log::Warn("audio", "failed to resume SDL audio device: {}", SDL_GetError());
        }
        s_audio.rate_remainder = 0;
        s_audio.initialized = true;
        return 0;
    }

    void Psyz_AudioDestroy(void)
    {
        if (s_audio.device != 0)
        {
            SDL_SetAudioPostmixCallback(s_audio.device, nullptr, nullptr);
            s_audio.device = 0;
        }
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
        if (s_audio.stream != nullptr)
        {
            SDL_SetAudioStreamGain(s_audio.stream, 0.0F);
            SDL_PauseAudioStreamDevice(s_audio.stream);
        }
    }

    void Psyz_AudioUnpause(void)
    {
        if (s_audio.stream != nullptr)
        {
            ArmRamp();
            SDL_SetAudioStreamGain(s_audio.stream, 1.0F);
            SDL_ResumeAudioStreamDevice(s_audio.stream);
        }
    }

    int Psyz_AudioIsPaused(void)
    {
        return (s_audio.stream == nullptr || SDL_AudioStreamDevicePaused(s_audio.stream)) ? 1 : 0;
    }
}
// NOLINTEND(readability-identifier-naming)
