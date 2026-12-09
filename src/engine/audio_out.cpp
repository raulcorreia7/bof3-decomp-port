#include "audio_out.h"

#include "psx/audio.h"
#include "psx/resampler.h"
#include "psx/spu.h"

#include "core/endian.h"
#include "core/fs.h"
#include "core/log.h"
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
#include <cstdio>
#include <filesystem>
#include <numbers>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace engine
{
namespace
{
constexpr std::uint32_t kSampleRate = psx::kSpuSampleRate;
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

constexpr std::uint16_t kBitsPerSample = 16;
constexpr std::uint16_t kBitsPerByte = 8;
constexpr std::uint16_t kBlockAlign = kChannels * kBitsPerSample / kBitsPerByte;
constexpr std::uint32_t kHeaderSize = 44;
constexpr std::uint32_t kRiffHeaderBytes = 8;
constexpr std::uint32_t kFmtChunkSize = 16;
constexpr std::uint16_t kPcmAudioFormat = 1;
constexpr std::size_t kRiffSizeOffset = 4;
constexpr std::size_t kFmtSizeOffset = 16;
constexpr std::size_t kAudioFormatOffset = 20;
constexpr std::size_t kChannelsOffset = 22;
constexpr std::size_t kSampleRateOffset = 24;
constexpr std::size_t kByteRateOffset = 28;
constexpr std::size_t kBlockAlignOffset = 32;
constexpr std::size_t kBitsPerSampleOffset = 34;
constexpr std::size_t kDataTagOffset = 36;
constexpr std::size_t kDataSizeOffset = 40;
constexpr std::uint64_t kHeaderRefreshFrames = kSampleRate;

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
        PullFloatIntoStream(stream, additional_amount, paused, target_gain, low_pass);
        return;
    }
    PullS16IntoStream(stream, additional_amount, paused, target_gain, low_pass);
}

void AudioOut::PullFloatIntoStream(SDL_AudioStream* stream, int additional_amount, bool paused,
                                   float target_gain, bool low_pass)
{
    int frames_needed = (additional_amount + kBytesPerF32Frame - 1) / kBytesPerF32Frame;
    std::array<float, static_cast<std::size_t>(kPullChunkFrames) * kChannels> out{};
    while (frames_needed > 0)
    {
        const int batch = std::min(frames_needed, kPullChunkFrames);
        m_resampler.PullFloat(out.data(), static_cast<std::uint32_t>(batch), paused, target_gain);
        if (low_pass)
        {
            const std::size_t samples = static_cast<std::size_t>(batch) * kChannels;
            ApplyAudioLowPassFloat(std::span<float>(out.data(), samples), m_lp_alpha, m_lp_state);
        }
        SDL_PutAudioStreamData(stream, out.data(), batch * kBytesPerF32Frame);
        frames_needed -= batch;
    }
}

void AudioOut::PullS16IntoStream(SDL_AudioStream* stream, int additional_amount, bool paused,
                                 float target_gain, bool low_pass)
{
    int frames_needed = (additional_amount + kBytesPerS16Frame - 1) / kBytesPerS16Frame;
    std::array<std::int16_t, static_cast<std::size_t>(kPullChunkFrames) * kChannels> out{};
    while (frames_needed > 0)
    {
        const int batch = std::min(frames_needed, kPullChunkFrames);
        m_resampler.Pull(out.data(), static_cast<std::uint32_t>(batch), paused, target_gain);
        if (low_pass)
        {
            const std::size_t samples = static_cast<std::size_t>(batch) * kChannels;
            ApplyAudioLowPassS16(std::span<std::int16_t>(out.data(), samples), m_lp_alpha,
                                 m_lp_state);
        }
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
    m_resampler.Configure(out_freq, out_frames);
    m_lp_alpha = LowPassAlphaForRate(out_freq);
    m_lp_state = {0.0F, 0.0F};
    m_use_float = SDL_AUDIO_ISFLOAT(dev_spec.format) || dev_spec.format == 0;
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
    return std::clamp(1.0F - std::exp(-omega), 0.0F, 1.0F);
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
        stereo[i] = static_cast<std::int16_t>(std::clamp(state[0], kMinS16Float, kMaxS16Float));
        stereo[i + 1U] =
            static_cast<std::int16_t>(std::clamp(state[1], kMinS16Float, kMaxS16Float));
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

AudioRecorder::~AudioRecorder()
{
    Close();
}

std::uint32_t AudioRecorder::DataBytes() const noexcept
{
    return static_cast<std::uint32_t>(m_frames_written * kChannels * sizeof(std::int16_t));
}

void AudioRecorder::WriteHeader(std::uint32_t data_bytes)
{
    std::array<std::uint8_t, kHeaderSize> header = {'R', 'I', 'F', 'F', 0,   0,   0,   0,
                                                    'W', 'A', 'V', 'E', 'f', 'm', 't', ' '};
    core::WriteLe32(header.data() + kRiffSizeOffset, kHeaderSize - kRiffHeaderBytes + data_bytes);
    core::WriteLe32(header.data() + kFmtSizeOffset, kFmtChunkSize);
    core::WriteLe16(header.data() + kAudioFormatOffset, kPcmAudioFormat);
    core::WriteLe16(header.data() + kChannelsOffset, kChannels);
    core::WriteLe32(header.data() + kSampleRateOffset, kSampleRate);
    core::WriteLe32(header.data() + kByteRateOffset, kSampleRate * kBlockAlign);
    core::WriteLe16(header.data() + kBlockAlignOffset, kBlockAlign);
    core::WriteLe16(header.data() + kBitsPerSampleOffset, kBitsPerSample);
    constexpr std::array<std::uint8_t, 4> kDataTag = {'d', 'a', 't', 'a'};
    std::ranges::copy(kDataTag, header.begin() + kDataTagOffset);
    core::WriteLe32(header.data() + kDataSizeOffset, data_bytes);
    (void)core::SeekFile(m_file.get(), 0);
    (void)std::fwrite(header.data(), 1U, header.size(), m_file.get());
}

void AudioRecorder::Write(std::span<const std::int16_t> stereo_samples)
{
    const std::size_t frames = stereo_samples.size() / kChannels;
    if (!m_file || frames == 0U)
    {
        return;
    }
    const std::uint64_t prev_bucket = m_frames_written / kHeaderRefreshFrames;
    (void)std::fseek(m_file.get(), 0, SEEK_END);
    const std::size_t bytes = frames * kChannels * sizeof(std::int16_t);
    (void)std::fwrite(stereo_samples.data(), 1U, bytes, m_file.get());
    m_frames_written += frames;
    if (m_frames_written / kHeaderRefreshFrames != prev_bucket)
    {
        WriteHeader(DataBytes());
        (void)std::fseek(m_file.get(), 0, SEEK_END);
    }
}

bool AudioRecorder::Open(const std::filesystem::path& wav)
{
    Close();
    std::string error;
    if (!core::EnsureParentDir(wav, &error))
    {
        core::Log::Error("audio", "cannot write \"{}\": {}; no sound is recorded", wav.string(),
                         error);
        return false;
    }
    core::UniqueFile file = core::OpenFile(wav, "wb");
    if (!file)
    {
        core::Log::Error("audio", "cannot write \"{}\": open failed; no sound is recorded",
                         wav.string());
        return false;
    }
    m_file = std::move(file);
    m_frames_written = 0;
    WriteHeader(0);
    return true;
}

void AudioRecorder::Close()
{
    if (!m_file)
    {
        return;
    }
    WriteHeader(DataBytes());
    m_file.reset();
}

} // namespace engine
