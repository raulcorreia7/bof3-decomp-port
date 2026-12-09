#pragma once

#include "psx/audio.h"
#include "psx/resampler.h"

#include "core/raii.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

struct SDL_AudioStream;

namespace engine
{

struct AudioStreamDeleter
{
    void operator()(SDL_AudioStream* stream) const noexcept;
};

using UniqueAudioStream = core::UniqueHandle<SDL_AudioStream, AudioStreamDeleter>;

class AudioOut
{
public:
    AudioOut() = default;
    ~AudioOut();

    AudioOut(const AudioOut&) = delete;
    AudioOut& operator=(const AudioOut&) = delete;

    bool Open();
    void Close();

    void PushVBlank(std::span<const std::int16_t> stereo_samples, unsigned ff_substeps = 1U);

    void SetVolume(float volume);
    void SetLatencyTargetMs(int target_ms);
    void SetMuted(bool muted);
    void SetOutputMuted(bool muted);
    [[nodiscard]] bool IsOutputMuted() const;
    void SetPaused(bool paused);
    [[nodiscard]] bool IsPaused() const;
    void SetLowPassEnabled(bool enabled);
    [[nodiscard]] bool IsLowPassEnabled() const noexcept;
    void SetDeviceName(std::string_view name);

    [[nodiscard]] const std::string& DeviceName() const noexcept { return m_device_name; }

    [[nodiscard]] static std::vector<std::string> PlaybackDevices();
    void ArmSmoothRamp();
    void SetStepStats(float step_us, std::uint32_t active_voices);
    [[nodiscard]] psx::AudioStats Stats() const;

    static bool OnAppEventWatch(void* userdata, void* event_ptr);

private:
    bool OpenStream();
    void PullIntoStream(SDL_AudioStream* stream, int additional_amount);
    void PullFloatIntoStream(SDL_AudioStream* stream, int additional_amount, bool paused,
                             float target_gain, bool low_pass);
    void PullS16IntoStream(SDL_AudioStream* stream, int additional_amount, bool paused,
                           float target_gain, bool low_pass);
    bool HandleAppEvent(std::uint32_t event_type);
    static void OnPullCallback(void* userdata, SDL_AudioStream* stream, int additional_amount,
                               int total_amount);

    UniqueAudioStream m_stream;
    std::string m_device_name;
    std::array<float, 2> m_lp_state{0.0F, 0.0F};
    float m_lp_alpha = 1.0F;
    bool m_use_float = false;
    bool m_event_watch_installed = false;
    bool m_initialized = false;

    std::atomic<float> m_volume{1.0F};
    std::atomic<bool> m_muted{false};
    std::atomic<bool> m_output_muted{false};
    std::atomic<bool> m_paused{false};
    std::atomic<bool> m_low_pass{false};
    std::atomic<bool> m_in_background{false};
    std::atomic<bool> m_resume_after_background{false};
    std::atomic<float> m_last_step_us{0.0F};
    std::atomic<std::uint32_t> m_active_voices{0U};

    psx::AudioRingResampler m_resampler;
};

[[nodiscard]] float LowPassAlphaForRate(std::uint32_t sample_rate) noexcept;
void ApplyAudioLowPassFloat(std::span<float> stereo, float alpha,
                            std::array<float, 2>& state) noexcept;
void ApplyAudioLowPassS16(std::span<std::int16_t> stereo, float alpha,
                          std::array<float, 2>& state) noexcept;

class AudioRecorder
{
public:
    AudioRecorder() = default;
    ~AudioRecorder();

    AudioRecorder(const AudioRecorder&) = delete;
    AudioRecorder& operator=(const AudioRecorder&) = delete;

    bool Open(const std::filesystem::path& wav);
    void Write(std::span<const std::int16_t> stereo_samples);
    void Close();

private:
    [[nodiscard]] std::uint32_t DataBytes() const noexcept;
    void WriteHeader(std::uint32_t data_bytes);

    core::UniqueFile m_file;
    std::uint64_t m_frames_written = 0;
};

} // namespace engine
