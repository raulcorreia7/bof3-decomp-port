#include "frontend/audio_out.h"

#include "psx/audio.h"
#include "psx/resampler.h"

#include "core/log.h"
#include "core/math.h"
#include <SDL3/SDL_audio.h>
#include <SDL3/SDL_error.h>
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_hints.h>
#include <SDL3/SDL_init.h>
#include <SDL3/SDL_stdinc.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <numbers>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace frontend
{
namespace
{
constexpr std::uint32_t kSampleRate = psx::kAudioSampleRate;
constexpr std::uint16_t kChannels = 2;
constexpr int kChannelsInt = 2;
constexpr int kBytesPerS16Frame = kChannelsInt * static_cast<int>(sizeof(std::int16_t));
constexpr int kBytesPerF32Frame = kChannelsInt * static_cast<int>(sizeof(float));
constexpr int kPullChunkFrames = 512;
constexpr std::uint32_t kDefaultDevFrames = 512U;
constexpr float kLowPassCutoffHz = 8000.0F;
constexpr float kMinS16Float = -32768.0F;
constexpr float kMaxS16Float = 32767.0F;

SDL_AudioDeviceID ResolvePlaybackDeviceId(std::string_view device_name)
{
    if (device_name.empty())
    {
        return SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK;
    }
    int count = 0;
    SDL_AudioDeviceID* devices = SDL_GetAudioPlaybackDevices(&count);
    if (devices == nullptr)
    {
        return SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK;
    }
    SDL_AudioDeviceID found = SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK;
    for (int i = 0; i < count; ++i)
    {
        const char* name = SDL_GetAudioDeviceName(devices[i]);
        if (name != nullptr && std::string_view(name) == device_name)
        {
            found = devices[i];
            break;
        }
    }
    SDL_free(devices);
    if (found == SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK)
    {
        core::Log::Warn("audio", R"(playback device "{}" not found; using system default)",
                        device_name);
    }
    return found;
}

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
    const bool low_pass = m_low_pass.load(std::memory_order_relaxed);
    if (m_use_float)
    {
        PullTypedIntoStream<float>(
            stream, additional_amount, kBytesPerF32Frame,
            [&](float* p, std::uint32_t n) { m_resampler.PullFloat(p, n, paused, target_gain); },
            [&](std::span<float> s) { ApplyAudioLowPassFloat(s, m_lp_alpha, m_lp_state); },
            [&](std::span<float> s) { MixUiSfxFloat(s, muted); }, low_pass);
        return;
    }
    PullTypedIntoStream<std::int16_t>(
        stream, additional_amount, kBytesPerS16Frame,
        [&](std::int16_t* p, std::uint32_t n) { m_resampler.Pull(p, n, paused, target_gain); },
        [&](std::span<std::int16_t> s) { ApplyAudioLowPassS16(s, m_lp_alpha, m_lp_state); },
        [&](std::span<std::int16_t> s) { MixUiSfxS16(s, muted); }, low_pass);
}

template <typename Sample, typename PullFn, typename LowPassFn, typename MixFn>
void AudioOut::PullTypedIntoStream(SDL_AudioStream* stream, int additional_amount, int frame_bytes,
                                   PullFn pull, LowPassFn low_pass_fn, MixFn mix_sfx_fn,
                                   bool low_pass)
{
    int frames_needed = (additional_amount + frame_bytes - 1) / frame_bytes;
    std::array<Sample, static_cast<std::size_t>(kPullChunkFrames) * kChannels> out{};
    while (frames_needed > 0)
    {
        const int batch = std::min(frames_needed, kPullChunkFrames);
        const std::span<Sample> chunk(out.data(), static_cast<std::size_t>(batch) * kChannels);
        pull(out.data(), static_cast<std::uint32_t>(batch));
        if (low_pass)
        {
            low_pass_fn(chunk);
        }
        mix_sfx_fn(chunk);
        SDL_PutAudioStreamData(stream, out.data(), batch * frame_bytes);
        frames_needed -= batch;
    }
}

void AudioOut::PlayUiSfx(std::span<const std::int16_t> stereo_pcm, int sample_rate, float gain)
{
    if (stereo_pcm.size() < kChannels || sample_rate <= 0 || gain <= 0.0F)
    {
        return;
    }
    {
        const std::scoped_lock lock(m_ui_sfx_mutex);
        m_ui_sfx.pcm.assign(stereo_pcm.begin(), stereo_pcm.end());
        m_ui_sfx.pos = 0.0;
        m_ui_sfx.step = static_cast<double>(sample_rate) /
                        static_cast<double>(m_out_rate > 0U ? m_out_rate : kSampleRate);
        m_ui_sfx.gain = std::clamp(gain, 0.0F, 1.0F);
        m_ui_sfx.active = true;
    }
    if (m_stream && !m_in_background.load(std::memory_order_acquire))
    {
        (void)SDL_ResumeAudioStreamDevice(m_stream.get());
    }
}

void AudioOut::MixUiSfxFloat(std::span<float> stereo, bool muted) noexcept
{
    constexpr float kInvS16Scale = 1.0F / 32768.0F;
    const std::unique_lock lock(m_ui_sfx_mutex, std::try_to_lock);
    if (!lock.owns_lock() || !m_ui_sfx.active)
    {
        return;
    }
    const std::size_t src_frames = m_ui_sfx.pcm.size() / kChannels;
    if (src_frames == 0U)
    {
        m_ui_sfx.active = false;
        return;
    }
    const std::size_t dst_frames = stereo.size() / kChannels;
    const float scale = m_ui_sfx.gain * kInvS16Scale;
    for (std::size_t i = 0U; i < dst_frames; ++i)
    {
        const auto idx = static_cast<std::size_t>(m_ui_sfx.pos);
        if (idx >= src_frames)
        {
            m_ui_sfx.active = false;
            return;
        }
        if (!muted)
        {
            const std::size_t next = std::min(idx + 1U, src_frames - 1U);
            const float frac = static_cast<float>(m_ui_sfx.pos - static_cast<double>(idx));
            for (std::size_t ch = 0U; ch < kChannels; ++ch)
            {
                const float s0 = static_cast<float>(m_ui_sfx.pcm[(idx * kChannels) + ch]);
                const float s1 = static_cast<float>(m_ui_sfx.pcm[(next * kChannels) + ch]);
                const float mixed =
                    stereo[(i * kChannels) + ch] + ((s0 + ((s1 - s0) * frac)) * scale);
                stereo[(i * kChannels) + ch] = std::clamp(mixed, -1.0F, 1.0F);
            }
        }
        m_ui_sfx.pos += m_ui_sfx.step;
    }
}

void AudioOut::MixUiSfxS16(std::span<std::int16_t> stereo, bool muted) noexcept
{
    constexpr float kMinS16 = -32768.0F;
    constexpr float kMaxS16 = 32767.0F;
    const std::unique_lock lock(m_ui_sfx_mutex, std::try_to_lock);
    if (!lock.owns_lock() || !m_ui_sfx.active)
    {
        return;
    }
    const std::size_t src_frames = m_ui_sfx.pcm.size() / kChannels;
    if (src_frames == 0U)
    {
        m_ui_sfx.active = false;
        return;
    }
    const std::size_t dst_frames = stereo.size() / kChannels;
    for (std::size_t i = 0U; i < dst_frames; ++i)
    {
        const auto idx = static_cast<std::size_t>(m_ui_sfx.pos);
        if (idx >= src_frames)
        {
            m_ui_sfx.active = false;
            return;
        }
        if (!muted)
        {
            const std::size_t next = std::min(idx + 1U, src_frames - 1U);
            const float frac = static_cast<float>(m_ui_sfx.pos - static_cast<double>(idx));
            for (std::size_t ch = 0U; ch < kChannels; ++ch)
            {
                const float s0 = static_cast<float>(m_ui_sfx.pcm[(idx * kChannels) + ch]);
                const float s1 = static_cast<float>(m_ui_sfx.pcm[(next * kChannels) + ch]);
                const float mixed = static_cast<float>(stereo[(i * kChannels) + ch]) +
                                    ((s0 + ((s1 - s0) * frac)) * m_ui_sfx.gain);
                stereo[(i * kChannels) + ch] =
                    static_cast<std::int16_t>(std::clamp(mixed, kMinS16, kMaxS16));
            }
        }
        m_ui_sfx.pos += m_ui_sfx.step;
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

bool AudioOut::OpenStream()
{
    const SDL_AudioDeviceID dev_id = ResolvePlaybackDeviceId(m_device_name);
    SDL_AudioSpec dev_spec{};
    int dev_frames = 0;
    if (!SDL_GetAudioDeviceFormat(dev_id, &dev_spec, &dev_frames))
    {
        dev_spec.freq = static_cast<int>(kSampleRate);
        dev_frames = static_cast<int>(kDefaultDevFrames);
    }
    const std::uint32_t out_freq =
        dev_spec.freq > 0 ? static_cast<std::uint32_t>(dev_spec.freq) : kSampleRate;
    const std::uint32_t out_frames =
        dev_frames > 0 ? static_cast<std::uint32_t>(dev_frames) : kDefaultDevFrames;
    m_out_rate = out_freq;
    m_resampler.Configure(out_freq, out_frames);
    m_lp_alpha = LowPassAlphaForRate(out_freq);
    m_lp_state = {0.0F, 0.0F};
    m_use_float = SDL_AUDIO_ISFLOAT(dev_spec.format) || dev_spec.format == SDL_AUDIO_UNKNOWN;
    const SDL_AudioSpec spec{
        .format = m_use_float ? SDL_AUDIO_F32 : SDL_AUDIO_S16,
        .channels = kChannelsInt,
        .freq = static_cast<int>(out_freq),
    };
    m_stream.reset(SDL_OpenAudioDeviceStream(dev_id, &spec, &AudioOut::OnPullCallback, this));
    if (!m_stream)
    {
        core::Log::Error("audio", "failed to open SDL audio stream: {}", SDL_GetError());
        return false;
    }
    if (!m_paused.load(std::memory_order_acquire) && !SDL_ResumeAudioStreamDevice(m_stream.get()))
    {
        core::Log::Warn("audio", "failed to resume SDL audio device: {}", SDL_GetError());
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
    if (!OpenStream())
    {
        return false;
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
    m_volume.store(core::Clamp(volume, 0.0F, 1.0F), std::memory_order_release);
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

void AudioOut::SetLowPassEnabled(bool enabled)
{
    m_low_pass.store(enabled, std::memory_order_relaxed);
}

bool AudioOut::IsLowPassEnabled() const noexcept
{
    return m_low_pass.load(std::memory_order_relaxed);
}

void AudioOut::SetDeviceName(std::string_view name)
{
    if (m_device_name == name)
    {
        return;
    }
    m_device_name.assign(name);
    if (m_initialized && !m_output_muted.load(std::memory_order_acquire))
    {
        m_stream.reset();
        (void)OpenStream();
    }
}

std::vector<std::string> AudioOut::PlaybackDevices()
{
    std::vector<std::string> out;
    if (!SDL_WasInit(SDL_INIT_AUDIO) && !SDL_InitSubSystem(SDL_INIT_AUDIO))
    {
        return out;
    }
    int count = 0;
    SDL_AudioDeviceID* devices = SDL_GetAudioPlaybackDevices(&count);
    if (devices == nullptr)
    {
        return out;
    }
    out.reserve(static_cast<std::size_t>(std::max(0, count)));
    for (int i = 0; i < count; ++i)
    {
        if (const char* name = SDL_GetAudioDeviceName(devices[i]); name != nullptr && *name != '\0')
        {
            out.emplace_back(name);
        }
    }
    SDL_free(devices);
    return out;
}

float LowPassAlphaForRate(std::uint32_t sample_rate) noexcept
{
    const float rate = static_cast<float>(std::max(sample_rate, 1U));
    const float omega = 2.0F * std::numbers::pi_v<float> * kLowPassCutoffHz / rate;
    return core::Clamp(1.0F - std::exp(-omega), 0.0F, 1.0F);
}

void ApplyAudioLowPassFloat(std::span<float> stereo, float alpha,
                            std::array<float, 2>& state) noexcept
{
    for (std::size_t i = 0; i + 1U < stereo.size(); i += kChannels)
    {
        state[0] += alpha * (stereo[i] - state[0]);
        state[1] += alpha * (stereo[i + 1U] - state[1]);
        stereo[i] = state[0];
        stereo[i + 1U] = state[1];
    }
}

void ApplyAudioLowPassS16(std::span<std::int16_t> stereo, float alpha,
                          std::array<float, 2>& state) noexcept
{
    for (std::size_t i = 0; i + 1U < stereo.size(); i += kChannels)
    {
        state[0] += alpha * (static_cast<float>(stereo[i]) - state[0]);
        state[1] += alpha * (static_cast<float>(stereo[i + 1U]) - state[1]);
        stereo[i] = static_cast<std::int16_t>(core::Clamp(state[0], kMinS16Float, kMaxS16Float));
        stereo[i + 1U] =
            static_cast<std::int16_t>(core::Clamp(state[1], kMinS16Float, kMaxS16Float));
    }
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

psx::AudioStats AudioOut::Stats() const
{
    const psx::ResamplerStats rs = m_resampler.Stats();
    return psx::AudioStats{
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

} // namespace frontend
