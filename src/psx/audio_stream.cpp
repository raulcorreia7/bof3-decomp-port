#include "psx/audio.h"
#include "psx/audio_resampler.h"
#include "psx/backend.h"
#include "psx/console.h"
#include "psx/host_platform.h"
#include "psx/spu.h"

#include "core/log.h"
#include "core/profile.h"
#include "core/raii.h"
#include <SDL3/SDL_audio.h>
#include <SDL3/SDL_error.h>
#include <SDL3/SDL_hints.h>
#include <SDL3/SDL_init.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    long GetVideoMode(void);
    void PsxBackend_SpuFlushCdRing(void);
    std::size_t PsxBackend_SpuSnapshotSize(void);
    int PsxBackend_SpuCaptureSnapshot(void* dst, std::size_t size);
    int PsxBackend_SpuRestoreSnapshot(const void* src, std::size_t size);
}

// NOLINTEND(readability-identifier-naming)

namespace
{
constexpr int kChannels = 2;
constexpr int kBytesPerS16Frame = kChannels * static_cast<int>(sizeof(std::int16_t));
constexpr int kBytesPerF32Frame = kChannels * static_cast<int>(sizeof(float));
constexpr std::uint64_t kSampleRate = psx::kSpuSampleRate;
constexpr std::uint64_t kNtscRateNum = 60000;
constexpr std::uint64_t kNtscRateDen = 1001;
constexpr std::uint64_t kPalRateNum = 50;
constexpr std::uint64_t kPalRateDen = 1;
constexpr int kChunkFrames = 1024;
constexpr int kPullChunkFrames = 512;
constexpr std::uint32_t kDefaultDevFrames = 512U;

struct AudioStreamDeleter
{
    void operator()(SDL_AudioStream* stream) const noexcept
    {
        if (stream != nullptr)
        {
            SDL_DestroyAudioStream(stream);
        }
    }
};

using UniqueAudioStream = core::UniqueHandle<SDL_AudioStream, AudioStreamDeleter>;

struct AudioStreamState
{
    UniqueAudioStream stream;
    bool use_float = false;
    psx::AudioTapFn tap = nullptr;
    void* tap_userdata = nullptr;
    psx::AudioTapFn digest_tap = nullptr;
    void* digest_tap_userdata = nullptr;
    psx::SndSnapshotSizeFn snd_snap_size = nullptr;
    psx::SndCaptureSnapshotFn snd_snap_capture = nullptr;
    psx::SndRestoreSnapshotFn snd_snap_restore = nullptr;
    bool initialized = false;
    std::uint64_t rate_remainder = 0;

    std::atomic<float> volume{1.0F};
    std::atomic<bool> muted{false};
    std::atomic<bool> output_muted{false};
    std::atomic<bool> paused{false};
    std::atomic<float> last_spu_pull_us{0.0F};
    std::atomic<std::uint32_t> active_voices{0U};

    psx::AudioRingResampler resampler;
};

AudioStreamState s_audio;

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

void SDLCALL AudioPullCallback([[maybe_unused]] void* userdata, SDL_AudioStream* stream,
                               int additional_amount, [[maybe_unused]] int total_amount)
{
    if (additional_amount <= 0)
    {
        return;
    }
    const bool paused = s_audio.paused.load(std::memory_order_acquire);
    const bool muted = s_audio.muted.load(std::memory_order_acquire) ||
                       s_audio.output_muted.load(std::memory_order_acquire);
    const float target_gain =
        (paused || muted) ? 0.0F : s_audio.volume.load(std::memory_order_acquire);

    if (s_audio.use_float)
    {
        int frames_needed = (additional_amount + kBytesPerF32Frame - 1) / kBytesPerF32Frame;
        std::array<float, static_cast<std::size_t>(kPullChunkFrames) * kChannels> out{};
        while (frames_needed > 0)
        {
            const int batch = std::min(frames_needed, kPullChunkFrames);
            s_audio.resampler.PullFloat(out.data(), static_cast<std::uint32_t>(batch), paused,
                                        target_gain);
            SDL_PutAudioStreamData(stream, out.data(), batch * kBytesPerF32Frame);
            frames_needed -= batch;
        }
        return;
    }
    int frames_needed = (additional_amount + kBytesPerS16Frame - 1) / kBytesPerS16Frame;
    std::array<std::int16_t, static_cast<std::size_t>(kPullChunkFrames) * kChannels> out{};
    while (frames_needed > 0)
    {
        const int batch = std::min(frames_needed, kPullChunkFrames);
        s_audio.resampler.Pull(out.data(), static_cast<std::uint32_t>(batch), paused, target_gain);
        SDL_PutAudioStreamData(stream, out.data(), batch * kBytesPerS16Frame);
        frames_needed -= batch;
    }
}

void PushLiveChunk(const std::int16_t* samples, std::uint32_t frames, unsigned ff_substeps,
                   bool muted)
{
    if (ff_substeps > 1U)
    {
        s_audio.resampler.PushDecimated(samples, frames, ff_substeps);
        return;
    }
    if (!muted || s_audio.resampler.FillFrames() < s_audio.resampler.TargetFillFrames())
    {
        s_audio.resampler.Push(samples, frames);
    }
}

bool OpenLiveAudioStream()
{
    if (!SDL_WasInit(SDL_INIT_AUDIO) && !SDL_InitSubSystem(SDL_INIT_AUDIO))
    {
        core::Log::Error("audio", "failed to init SDL audio: {}", SDL_GetError());
        return false;
    }
    SDL_SetHint(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES, "512");

    SDL_AudioSpec dev_spec{};
    int dev_frames = 0;
    if (!SDL_GetAudioDeviceFormat(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &dev_spec, &dev_frames))
    {
        dev_spec.freq = static_cast<int>(kSampleRate);
        dev_frames = static_cast<int>(kDefaultDevFrames);
    }
    const std::uint32_t out_freq =
        dev_spec.freq > 0 ? static_cast<std::uint32_t>(dev_spec.freq) : psx::kSpuSampleRate;
    const std::uint32_t out_frames =
        dev_frames > 0 ? static_cast<std::uint32_t>(dev_frames) : kDefaultDevFrames;
    s_audio.resampler.Configure(out_freq, out_frames);

    const bool prefer_float = SDL_AUDIO_ISFLOAT(dev_spec.format) || dev_spec.format == 0;
    s_audio.use_float = prefer_float;
    const SDL_AudioSpec spec{
        .format = prefer_float ? SDL_AUDIO_F32 : SDL_AUDIO_S16,
        .channels = kChannels,
        .freq = static_cast<int>(out_freq),
    };
    s_audio.stream.reset(SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec,
                                                   AudioPullCallback, &s_audio));
    if (!s_audio.stream)
    {
        core::Log::Error("audio", "failed to open SDL audio stream: {}", SDL_GetError());
        return false;
    }
    if (!s_audio.paused.load(std::memory_order_acquire) &&
        !SDL_ResumeAudioStreamDevice(s_audio.stream.get()))
    {
        core::Log::Warn("audio", "failed to resume SDL audio device: {}", SDL_GetError());
    }
    return true;
}

}

namespace psx
{

void InitAudio()
{
    PsxBackend_AudioInit();
}

void InitSpu()
{
    ActiveConsole()->events.SetVideoModeSource(
        []() -> std::int32_t { return static_cast<std::int32_t>(GetVideoMode()); });
    PsxBackend_SpuInit();
}

void PullSpuSamples(std::int16_t* dst, int frames)
{
    PsxBackend_SpuPullSamples(dst, frames);
}

void FlushSpuCdRing()
{
    PsxBackend_SpuFlushCdRing();
}

bool CaptureSpuSnapshot(std::vector<std::uint8_t>& spu_out)
{
    const std::size_t size = PsxBackend_SpuSnapshotSize();
    spu_out.clear();
    spu_out.resize(size);
    if (PsxBackend_SpuCaptureSnapshot(spu_out.data(), spu_out.size()) == 0)
    {
        spu_out.clear();
        return false;
    }
    return true;
}

bool RestoreSpuSnapshot(std::span<const std::uint8_t> spu_in)
{
    return PsxBackend_SpuRestoreSnapshot(spu_in.data(), spu_in.size()) != 0;
}

void SetSndSnapshotHooks(SndSnapshotSizeFn size_fn, SndCaptureSnapshotFn capture_fn,
                         SndRestoreSnapshotFn restore_fn) noexcept
{
    s_audio.snd_snap_size = size_fn;
    s_audio.snd_snap_capture = capture_fn;
    s_audio.snd_snap_restore = restore_fn;
}

bool CaptureSndSnapshot(std::vector<std::uint8_t>& out)
{
    const std::size_t libsnd_bytes =
        s_audio.snd_snap_size != nullptr ? s_audio.snd_snap_size() : 0U;
    out.resize(sizeof(std::uint64_t) + libsnd_bytes);
    const std::uint64_t rem = s_audio.rate_remainder;
    std::memcpy(out.data(), &rem, sizeof(rem));
    if (libsnd_bytes > 0U && s_audio.snd_snap_capture != nullptr)
    {
        if (s_audio.snd_snap_capture(out.data() + sizeof(rem), libsnd_bytes) == 0)
        {
            out.clear();
            return false;
        }
    }
    return true;
}

bool ValidateSndSnapshot(std::span<const std::uint8_t> in) noexcept
{
    const std::size_t libsnd_bytes =
        s_audio.snd_snap_size != nullptr ? s_audio.snd_snap_size() : 0U;
    return in.size() == sizeof(std::uint64_t) + libsnd_bytes;
}

bool RestoreSndSnapshot(std::span<const std::uint8_t> in)
{
    if (!ValidateSndSnapshot(in))
    {
        return false;
    }
    std::uint64_t rem = 0U;
    std::memcpy(&rem, in.data(), sizeof(rem));
    s_audio.rate_remainder = rem;
    const std::size_t libsnd_bytes = in.size() - sizeof(rem);
    if (libsnd_bytes > 0U && s_audio.snd_snap_restore != nullptr)
    {
        return s_audio.snd_snap_restore(in.data() + sizeof(rem), libsnd_bytes) != 0;
    }
    return true;
}

void SetSpuWriteObserver(SpuWriteObserverFn observer)
{
    SetGlobalSpuWriteObserver(observer);
}

void SetAudioTap(AudioTapFn tap, void* userdata)
{
    s_audio.tap = tap;
    s_audio.tap_userdata = userdata;
}

void SetAudioDigestTap(AudioTapFn tap, void* userdata)
{
    s_audio.digest_tap = tap;
    s_audio.digest_tap_userdata = userdata;
}

void ArmAudioSmoothRamp()
{
    s_audio.resampler.ArmSmoothRamp();
}

void ShutdownAudio()
{
    s_audio.stream.reset();
    s_audio.use_float = false;
    s_audio.tap = nullptr;
    s_audio.tap_userdata = nullptr;
    s_audio.digest_tap = nullptr;
    s_audio.digest_tap_userdata = nullptr;
    s_audio.rate_remainder = 0;
    s_audio.paused.store(false, std::memory_order_release);
    s_audio.last_spu_pull_us.store(0.0F, std::memory_order_release);
    s_audio.active_voices.store(0U, std::memory_order_release);
    s_audio.initialized = false;
}

void PumpAudioVBlank(unsigned ff_substeps)
{
    BOF3_ZONE_SCOPED_N("SPU::PumpVBlank");
    const bool paused = s_audio.paused.load(std::memory_order_acquire);
    const bool live_active = static_cast<bool>(s_audio.stream) && !paused;
    if (paused && s_audio.tap == nullptr && s_audio.digest_tap == nullptr)
    {
        return;
    }
    int remaining = FramesForOneVBlank();
    std::array<std::int16_t,
               static_cast<std::size_t>(kChunkFrames) * static_cast<std::size_t>(kChannels)>
        buffer{};
    const bool muted = s_audio.muted.load(std::memory_order_acquire);
    std::int64_t spu_ns = 0;
    while (remaining > 0)
    {
        const int frames = std::min(kChunkFrames, remaining);
        const auto t0 = std::chrono::steady_clock::now();
        PullSpuSamples(buffer.data(), frames);
        const auto t1 = std::chrono::steady_clock::now();
        spu_ns += std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count();
        if (s_audio.tap != nullptr)
        {
            s_audio.tap(buffer.data(), frames, s_audio.tap_userdata);
        }
        if (s_audio.digest_tap != nullptr)
        {
            s_audio.digest_tap(buffer.data(), frames, s_audio.digest_tap_userdata);
        }
        if (live_active)
        {
            PushLiveChunk(buffer.data(), static_cast<std::uint32_t>(frames), ff_substeps, muted);
        }
        remaining -= frames;
    }
    constexpr float kNsPerUs = 1000.0F;
    s_audio.last_spu_pull_us.store(static_cast<float>(spu_ns) / kNsPerUs,
                                   std::memory_order_release);
    s_audio.active_voices.store(GlobalSpu().ActiveVoiceCount(), std::memory_order_release);
}

void SetAudioVolume(float volume)
{
    s_audio.volume.store(std::clamp(volume, 0.0F, 1.0F), std::memory_order_release);
}

void SetAudioMusicVolume(float volume)
{
    GlobalSpu().SetMusicVolume(volume);
}

void SetAudioSfxVolume(float volume)
{
    GlobalSpu().SetSfxVolume(volume);
}

void SetAudioLatencyTargetMs(int target_ms)
{
    s_audio.resampler.SetLatencyTargetMs(target_ms);
}

void SetAudioMuted(bool muted)
{
    s_audio.muted.store(muted, std::memory_order_release);
}

void SetAudioOutputMuted(bool muted)
{
    s_audio.output_muted.store(muted, std::memory_order_release);
}

bool IsAudioOutputMuted()
{
    return s_audio.output_muted.load(std::memory_order_acquire);
}

void SetAudioPaused(bool paused)
{
    const bool prev = s_audio.paused.exchange(paused, std::memory_order_acq_rel);
    if (s_audio.stream)
    {
        if (paused && !prev)
        {
            (void)SDL_PauseAudioStreamDevice(s_audio.stream.get());
        }
        else if (prev && !paused)
        {
            s_audio.resampler.ArmSmoothRamp();
            (void)SDL_ResumeAudioStreamDevice(s_audio.stream.get());
        }
    }
    else if (prev && !paused)
    {
        s_audio.resampler.ArmSmoothRamp();
    }
}

bool IsAudioPaused()
{
    return s_audio.paused.load(std::memory_order_acquire);
}

AudioStats GetAudioStats()
{
    const ResamplerStats rs = s_audio.resampler.Stats();
    return AudioStats{
        .ring_fill_ms = rs.ring_fill_ms,
        .ring_fill_pct = rs.ring_fill_pct,
        .hardware_period_ms = rs.hardware_period_ms,
        .total_latency_ms = rs.total_latency_ms,
        .drc_ratio = rs.drc_ratio,
        .spu_pull_us = s_audio.last_spu_pull_us.load(std::memory_order_acquire),
        .device_sample_rate = s_audio.resampler.DeviceFreq(),
        .underruns = rs.underruns,
        .overflows = rs.overflows,
        .active_voices = s_audio.active_voices.load(std::memory_order_acquire),
    };
}

}

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    int PsxBackend_AudioInit(void)
    {
        if (s_audio.initialized)
        {
            return 0;
        }
        psx::InitSpu();
        if (!s_audio.output_muted.load(std::memory_order_acquire) && !OpenLiveAudioStream())
        {
            return -1;
        }
        s_audio.rate_remainder = 0;
        s_audio.initialized = true;
        return 0;
    }

    void PsxBackend_AudioDestroy(void)
    {
        psx::ShutdownAudio();
    }

    void PsxBackend_AudioLock(void) {}

    void PsxBackend_AudioUnlock(void) {}

    void PsxBackend_AudioPause(void)
    {
        psx::SetAudioPaused(true);
    }

    void PsxBackend_AudioUnpause(void)
    {
        psx::SetAudioPaused(false);
    }

    int PsxBackend_AudioIsPaused(void)
    {
        return psx::IsAudioPaused() ? 1 : 0;
    }
}
// NOLINTEND(readability-identifier-naming)
