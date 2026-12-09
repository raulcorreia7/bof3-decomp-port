#pragma once

#include "psx/audio.h"
#include "psx/resampler.h"

#include "core/raii.h"

#include <atomic>
#include <cstdint>
#include <span>

struct SDL_AudioStream;

namespace psx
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
    void ArmSmoothRamp();
    void SetStepStats(float step_us, std::uint32_t active_voices);
    [[nodiscard]] AudioStats Stats() const;

    static bool OnAppEventWatch(void* userdata, void* event_ptr);

private:
    void PullIntoStream(SDL_AudioStream* stream, int additional_amount);
    bool HandleAppEvent(std::uint32_t event_type);
    static void OnPullCallback(void* userdata, SDL_AudioStream* stream, int additional_amount,
                               int total_amount);

    UniqueAudioStream m_stream;
    bool m_use_float = false;
    bool m_event_watch_installed = false;
    bool m_initialized = false;

    std::atomic<float> m_volume{1.0F};
    std::atomic<bool> m_muted{false};
    std::atomic<bool> m_output_muted{false};
    std::atomic<bool> m_paused{false};
    std::atomic<bool> m_in_background{false};
    std::atomic<bool> m_resume_after_background{false};
    std::atomic<float> m_last_step_us{0.0F};
    std::atomic<std::uint32_t> m_active_voices{0U};

    AudioRingResampler m_resampler;
};

} // namespace psx
