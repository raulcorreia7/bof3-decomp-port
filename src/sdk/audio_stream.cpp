#include "sdk/audio.h"

#include "core/log.h"

#include <SDL3/SDL.h>
#include <psyz/spu.h>

#include <algorithm>
#include <array>
#include <cstdint>

namespace {
constexpr int kChannels = 2;
constexpr int kBytesPerFrame = kChannels * static_cast<int>(sizeof(short));
constexpr std::uint64_t kSampleRate = PSYZ_SPU_SAMPLE_RATE;
constexpr std::uint64_t kFrameRateNum = 60000;
constexpr std::uint64_t kFrameRateDen = 1001;
constexpr int kChunkFrames = 1024;
constexpr int kTargetQueuedMs = 40;
constexpr int kMaxQueuedMs = 200;
constexpr int kTargetQueuedBytes =
    static_cast<int>(kSampleRate * kTargetQueuedMs / 1000) * kBytesPerFrame;
constexpr int kMaxQueuedBytes =
    static_cast<int>(kSampleRate * kMaxQueuedMs / 1000) * kBytesPerFrame;
constexpr float kMaxRateSkew = 0.005F;

SDL_AudioStream* g_stream = nullptr;
bool g_initialized = false;
std::uint64_t g_vsyncs = 0;
std::uint64_t g_frames_pushed = 0;

void UpdateDynamicRateControl() {
    if (!g_stream || SDL_AudioStreamDevicePaused(g_stream)) {
        return;
    }
    const int queued = SDL_GetAudioStreamQueued(g_stream);
    if (queued > kMaxQueuedBytes) {
        SDL_ClearAudioStream(g_stream);
        SDL_SetAudioStreamFrequencyRatio(g_stream, 1.0F);
        return;
    }
    const float error = static_cast<float>(queued - kTargetQueuedBytes) /
                        static_cast<float>(kTargetQueuedBytes);
    const float clamped = std::clamp(error, -1.0F, 1.0F);
    SDL_SetAudioStreamFrequencyRatio(g_stream, 1.0F + (clamped * kMaxRateSkew));
}
}

namespace bof3 {
void PumpLiveAudio(std::uint64_t vsyncs) {
    if (!g_stream || vsyncs == 0 || SDL_AudioStreamDevicePaused(g_stream)) {
        return;
    }
    g_vsyncs += vsyncs;
    const std::uint64_t due = g_vsyncs * kSampleRate * kFrameRateDen / kFrameRateNum;
    std::array<short, kChunkFrames * kChannels> buffer{};
    while (g_frames_pushed < due) {
        const auto frames =
            static_cast<int>(std::min<std::uint64_t>(kChunkFrames, due - g_frames_pushed));
        Psyz_SpuPullSamples(buffer.data(), frames);
        SDL_PutAudioStreamData(g_stream, buffer.data(), frames * kBytesPerFrame);
        g_frames_pushed += static_cast<std::uint64_t>(frames);
    }
    UpdateDynamicRateControl();
}
}

extern "C" {
int Psyz_AudioInit(void) {
    if (g_initialized) {
        return 0;
    }
    Psyz_SpuInit();
    if (!SDL_WasInit(SDL_INIT_AUDIO) && !SDL_InitSubSystem(SDL_INIT_AUDIO)) {
        bof3::Log::Error("audio", "failed to init SDL audio: {}", SDL_GetError());
        return -1;
    }
    const SDL_AudioSpec spec{
        .format = SDL_AUDIO_S16,
        .channels = kChannels,
        .freq = static_cast<int>(kSampleRate),
    };
    g_stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr,
                                         nullptr);
    if (!g_stream) {
        bof3::Log::Error("audio", "failed to open SDL audio stream: {}", SDL_GetError());
        return -1;
    }
    if (!SDL_ResumeAudioStreamDevice(g_stream)) {
        bof3::Log::Warn("audio", "failed to resume SDL audio device: {}", SDL_GetError());
    }
    g_vsyncs = 0;
    g_frames_pushed = 0;
    g_initialized = true;
    return 0;
}

void Psyz_AudioDestroy(void) {
    if (g_stream) {
        SDL_DestroyAudioStream(g_stream);
        g_stream = nullptr;
    }
    g_initialized = false;
}

void Psyz_AudioLock(void) {}

void Psyz_AudioUnlock(void) {}

void Psyz_AudioPause(void) {
    if (g_stream) {
        SDL_PauseAudioStreamDevice(g_stream);
    }
}

void Psyz_AudioUnpause(void) {
    if (g_stream) {
        SDL_ResumeAudioStreamDevice(g_stream);
    }
}

int Psyz_AudioIsPaused(void) {
    return (!g_stream || SDL_AudioStreamDevicePaused(g_stream)) ? 1 : 0;
}
}
