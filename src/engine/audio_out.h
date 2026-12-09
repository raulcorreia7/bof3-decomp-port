#pragma once

#include "core/raii.h"

#include <cstdint>
#include <filesystem>

namespace engine
{

class AudioRecorder
{
public:
    AudioRecorder() = default;
    ~AudioRecorder();

    AudioRecorder(const AudioRecorder&) = delete;
    AudioRecorder& operator=(const AudioRecorder&) = delete;

    bool Open(const std::filesystem::path& wav);
    void Close();

private:
    static void WriteAudioTap(const std::int16_t* samples, int frames, void* userdata);
    void OnSamples(const std::int16_t* samples, int frames);
    [[nodiscard]] std::uint32_t DataBytes() const noexcept;
    void WriteHeader(std::uint32_t data_bytes);

    core::UniqueFile m_file;
    std::uint64_t m_frames_written = 0;
};

} // namespace engine
