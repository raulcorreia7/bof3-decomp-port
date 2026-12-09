#pragma once

#include "core/raii.h"
#include "frontend/audio_out.h"

#include <cstdint>
#include <filesystem>
#include <span>

namespace engine
{

using frontend::ApplyAudioLowPassFloat;
using frontend::ApplyAudioLowPassS16;
using frontend::AudioOut;
using frontend::AudioStreamDeleter;
using frontend::LowPassAlphaForRate;
using frontend::UniqueAudioStream;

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
