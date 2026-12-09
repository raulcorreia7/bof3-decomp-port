#include "audio_out.h"

#include "psx/audio.h"

#include "core/endian.h"
#include "core/fs.h"
#include "core/log.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <string>
#include <utility>

namespace engine
{
namespace
{
constexpr std::uint32_t kSampleRate = 44100;
constexpr std::uint16_t kChannels = 2;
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
} // namespace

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

void AudioRecorder::WriteAudioTap(const std::int16_t* samples, int frames, void* userdata)
{
    if (auto* self = static_cast<AudioRecorder*>(userdata))
    {
        self->OnSamples(samples, frames);
    }
}

void AudioRecorder::OnSamples(const std::int16_t* samples, int frames)
{
    if (!m_file || samples == nullptr || frames <= 0)
    {
        return;
    }
    const std::uint64_t prev_bucket = m_frames_written / kHeaderRefreshFrames;
    (void)std::fseek(m_file.get(), 0, SEEK_END);
    const std::size_t bytes = static_cast<std::size_t>(frames) * kChannels * sizeof(std::int16_t);
    (void)std::fwrite(samples, 1U, bytes, m_file.get());
    m_frames_written += static_cast<std::uint64_t>(frames);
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
    psx::InitSpu();
    psx::SetAudioTap(&AudioRecorder::WriteAudioTap, this);
    return true;
}

void AudioRecorder::Close()
{
    psx::SetAudioTap(nullptr, nullptr);
    if (!m_file)
    {
        return;
    }
    WriteHeader(DataBytes());
    m_file.reset();
}

} // namespace engine
