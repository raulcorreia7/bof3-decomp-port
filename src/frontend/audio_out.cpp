#include "frontend/audio_out.h"

#include "psx/audio.h"
#include "psx/resampler.h"
#include "psx/spu.h"

#include "core/log.h"
#include <SDL3/SDL_audio.h>
#include <SDL3/SDL_error.h>
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_hints.h>
#include <SDL3/SDL_init.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <span>

namespace psx
{
namespace
{
constexpr std::uint32_t kSampleRate = kSpuSampleRate;
constexpr std::uint16_t kChannels = 2;
constexpr int kChannelsInt = 2;
constexpr int kBytesPerS16Frame = kChannelsInt * static_cast<int>(sizeof(std::int16_t));
constexpr int kBytesPerF32Frame = kChannelsInt * static_cast<int>(sizeof(float));
constexpr int kPullChunkFrames = 512;
constexpr std::uint32_t kDefaultDevFrames = 512U;

bool SDLCALL WatchAudioAppEvent(void* userdata, SDL_Event* event)
{
    return AudioOut::OnAppEventWatch(userdata, event);
}

} // namespace

void AudioStreamDeleter::operator()(SDL_AudioStream* stream) const noexcept
{
    if (stream != nullptr)
    {
        SDL_DestroyAudioStream(stream);
    }
}

AudioOut::~AudioOut()
{
    Close();
}

void AudioOut::PullIntoStream(SDL_AudioStream* stream, int additional_amount)
{
    if (additional_amount <= 0)
    {
        return;
    }
    const bool paused = m_paused.load(std::memory_order_acquire);
    const bool muted =
        m_muted.load(std::memory_order_acquire) || m_output_muted.load(std::memory_order_acquire);
    const float target_gain = (paused || muted) ? 0.0F : m_volume.load(std::memory_order_acquire);

    if (m_use_float)
    {
        int frames_needed = (additional_amount + kBytesPerF32Frame - 1) / kBytesPerF32Frame;
        std::array<float, static_cast<std::size_t>(kPullChunkFrames) * kChannels> out{};
        while (frames_needed > 0)
        {
            const int batch = std::min(frames_needed, kPullChunkFrames);
            m_resampler.PullFloat(out.data(), static_cast<std::uint32_t>(batch), paused,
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
        m_resampler.Pull(out.data(), static_cast<std::uint32_t>(batch), paused, target_gain);
        SDL_PutAudioStreamData(stream, out.data(), batch * kBytesPerS16Frame);
        frames_needed -= batch;
    }
}

bool AudioOut::HandleAppEvent(std::uint32_t event_type)
{
    if (event_type == SDL_EVENT_TERMINATING)
    {
        SetPaused(true);
    }
    else if (event_type == SDL_EVENT_WILL_ENTER_BACKGROUND ||
             event_type == SDL_EVENT_DID_ENTER_BACKGROUND)
    {
        if (!m_in_background.exchange(true, std::memory_order_acq_rel))
        {
            m_resume_after_background.store(!IsPaused(), std::memory_order_release);
        }
        SetPaused(true);
    }
    else if (event_type == SDL_EVENT_DID_ENTER_FOREGROUND)
    {
        m_in_background.store(false, std::memory_order_release);
        if (m_resume_after_background.exchange(false, std::memory_order_acq_rel))
        {
            SetPaused(false);
        }
    }
    return true;
}

void AudioOut::OnPullCallback(void* userdata, SDL_AudioStream* stream, int additional_amount,
                              [[maybe_unused]] int total_amount)
{
    if (auto* self = static_cast<AudioOut*>(userdata))
    {
        self->PullIntoStream(stream, additional_amount);
    }
}

bool AudioOut::OnAppEventWatch(void* userdata, void* event_ptr)
{
    if (auto* self = static_cast<AudioOut*>(userdata); self != nullptr && event_ptr != nullptr)
    {
        return self->HandleAppEvent(static_cast<const SDL_Event*>(event_ptr)->type);
    }
    return true;
}

bool AudioOut::Open()
{
    if (m_initialized)
    {
        return true;
    }
    if (m_output_muted.load(std::memory_order_acquire))
    {
        m_initialized = true;
        return true;
    }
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
        dev_spec.freq > 0 ? static_cast<std::uint32_t>(dev_spec.freq) : kSampleRate;
    const std::uint32_t out_frames =
        dev_frames > 0 ? static_cast<std::uint32_t>(dev_frames) : kDefaultDevFrames;
    m_resampler.Configure(out_freq, out_frames);
    m_use_float = SDL_AUDIO_ISFLOAT(dev_spec.format) || dev_spec.format == 0;
    const SDL_AudioSpec spec{
        .format = m_use_float ? SDL_AUDIO_F32 : SDL_AUDIO_S16,
        .channels = kChannelsInt,
        .freq = static_cast<int>(out_freq),
    };
    m_stream.reset(SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec,
                                             &AudioOut::OnPullCallback, this));
    if (!m_stream)
    {
        core::Log::Error("audio", "failed to open SDL audio stream: {}", SDL_GetError());
        return false;
    }
    if (!m_paused.load(std::memory_order_acquire) && !SDL_ResumeAudioStreamDevice(m_stream.get()))
    {
        core::Log::Warn("audio", "failed to resume SDL audio device: {}", SDL_GetError());
    }
    m_event_watch_installed = SDL_AddEventWatch(WatchAudioAppEvent, this);
    m_initialized = true;
    return true;
}

void AudioOut::Close()
{
    if (m_event_watch_installed)
    {
        SDL_RemoveEventWatch(WatchAudioAppEvent, this);
        m_event_watch_installed = false;
    }
    m_stream.reset();
    m_use_float = false;
    m_paused.store(false, std::memory_order_release);
    m_in_background.store(false, std::memory_order_release);
    m_resume_after_background.store(false, std::memory_order_release);
    m_last_step_us.store(0.0F, std::memory_order_release);
    m_active_voices.store(0U, std::memory_order_release);
    m_initialized = false;
}

void AudioOut::PushVBlank(std::span<const std::int16_t> stereo_samples, unsigned ff_substeps)
{
    if (!m_stream || m_paused.load(std::memory_order_acquire) || stereo_samples.empty())
    {
        return;
    }
    const auto frames = static_cast<std::uint32_t>(stereo_samples.size() / kChannels);
    if (frames == 0U)
    {
        return;
    }
    if (ff_substeps > 1U)
    {
        m_resampler.PushDecimated(stereo_samples.data(), frames, ff_substeps);
        return;
    }
    const bool muted = m_muted.load(std::memory_order_acquire);
    if (!muted || m_resampler.FillFrames() < m_resampler.TargetFillFrames())
    {
        m_resampler.Push(stereo_samples.data(), frames);
    }
}

void AudioOut::SetVolume(float volume)
{
    m_volume.store(std::clamp(volume, 0.0F, 1.0F), std::memory_order_release);
}

void AudioOut::SetLatencyTargetMs(int target_ms)
{
    m_resampler.SetLatencyTargetMs(target_ms);
}

void AudioOut::SetMuted(bool muted)
{
    m_muted.store(muted, std::memory_order_release);
}

void AudioOut::SetOutputMuted(bool muted)
{
    m_output_muted.store(muted, std::memory_order_release);
}

bool AudioOut::IsOutputMuted() const
{
    return m_output_muted.load(std::memory_order_acquire);
}

void AudioOut::SetPaused(bool paused)
{
    const bool prev = m_paused.exchange(paused, std::memory_order_acq_rel);
    if (m_stream)
    {
        if (paused && !prev)
        {
            (void)SDL_PauseAudioStreamDevice(m_stream.get());
        }
        else if (prev && !paused)
        {
            m_resampler.ArmSmoothRamp();
            (void)SDL_ResumeAudioStreamDevice(m_stream.get());
        }
    }
    else if (prev && !paused)
    {
        m_resampler.ArmSmoothRamp();
    }
}

bool AudioOut::IsPaused() const
{
    return m_paused.load(std::memory_order_acquire);
}

void AudioOut::ArmSmoothRamp()
{
    m_resampler.ArmSmoothRamp();
}

void AudioOut::SetStepStats(float step_us, std::uint32_t active_voices)
{
    m_last_step_us.store(step_us, std::memory_order_release);
    m_active_voices.store(active_voices, std::memory_order_release);
}

AudioStats AudioOut::Stats() const
{
    const ResamplerStats rs = m_resampler.Stats();
    return AudioStats{
        .ring_fill_ms = rs.ring_fill_ms,
        .ring_fill_pct = rs.ring_fill_pct,
        .hardware_period_ms = rs.hardware_period_ms,
        .total_latency_ms = rs.total_latency_ms,
        .drc_ratio = rs.drc_ratio,
        .spu_pull_us = m_last_step_us.load(std::memory_order_acquire),
        .device_sample_rate = m_resampler.DeviceFreq(),
        .underruns = rs.underruns,
        .overflows = rs.overflows,
        .active_voices = m_active_voices.load(std::memory_order_acquire),
    };
}

} // namespace psx
