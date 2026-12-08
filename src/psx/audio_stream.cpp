#include "base/log.h"
#include "psx/audio.h"

#include <SDL3/SDL_audio.h>
#include <SDL3/SDL_error.h>
#include <SDL3/SDL_init.h>
#include <psyz/spu.h>

#include <algorithm>
#include <array>
#include <cstdint>

namespace
{
constexpr int kChannels = 2;
constexpr int kBytesPerFrame = kChannels * static_cast<int>(sizeof(short));
constexpr std::uint64_t kSampleRate = PSYZ_SPU_SAMPLE_RATE;
constexpr std::uint64_t kFrameRateNum = 60000;
constexpr std::uint64_t kFrameRateDen = 1001;
constexpr int kChunkFrames = 1024;
constexpr int kTargetQueuedMs = 40;
constexpr int kMaxQueuedMs = 200;
constexpr std::uint64_t kMsPerSecond = 1000;
constexpr int kTargetQueuedBytes =
    static_cast<int>(kSampleRate * kTargetQueuedMs / kMsPerSecond) * kBytesPerFrame;
constexpr int kMaxQueuedBytes =
    static_cast<int>(kSampleRate * kMaxQueuedMs / kMsPerSecond) * kBytesPerFrame;
constexpr float kMaxRateSkew = 0.005F;

struct LiveAudioState
{
    SDL_AudioStream* stream = nullptr;
    bool initialized = false;
    std::uint64_t vsyncs = 0;
    std::uint64_t frames_pushed = 0;
};

LiveAudioState s_audio;

void UpdateDynamicRateControl()
{
    if (s_audio.stream == nullptr || SDL_AudioStreamDevicePaused(s_audio.stream))
    {
        return;
    }
    const int queued = SDL_GetAudioStreamQueued(s_audio.stream);
    if (queued > kMaxQueuedBytes)
    {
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
void PumpLiveAudio(std::uint64_t vsyncs)
{
    if (s_audio.stream == nullptr || vsyncs == 0 || SDL_AudioStreamDevicePaused(s_audio.stream))
    {
        return;
    }
    s_audio.vsyncs += vsyncs;
    const std::uint64_t due = s_audio.vsyncs * kSampleRate * kFrameRateDen / kFrameRateNum;
    std::array<short, kChunkFrames * kChannels> buffer{};
    while (s_audio.frames_pushed < due)
    {
        const auto frames =
            static_cast<int>(std::min<std::uint64_t>(kChunkFrames, due - s_audio.frames_pushed));
        Psyz_SpuPullSamples(buffer.data(), frames);
        SDL_PutAudioStreamData(s_audio.stream, buffer.data(), frames * kBytesPerFrame);
        s_audio.frames_pushed += static_cast<std::uint64_t>(frames);
    }
    UpdateDynamicRateControl();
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
        if (!SDL_ResumeAudioStreamDevice(s_audio.stream))
        {
            bof3::Log::Warn("audio", "failed to resume SDL audio device: {}", SDL_GetError());
        }
        s_audio.vsyncs = 0;
        s_audio.frames_pushed = 0;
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
        if (s_audio.stream != nullptr)
        {
            SDL_PauseAudioStreamDevice(s_audio.stream);
        }
    }

    void Psyz_AudioUnpause(void)
    {
        if (s_audio.stream != nullptr)
        {
            SDL_ResumeAudioStreamDevice(s_audio.stream);
        }
    }

    int Psyz_AudioIsPaused(void)
    {
        return (s_audio.stream == nullptr || SDL_AudioStreamDevicePaused(s_audio.stream)) ? 1 : 0;
    }
}
// NOLINTEND(readability-identifier-naming)
