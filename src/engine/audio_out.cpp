#include "audio_out.h"

#include "psx/audio.h"
#include "psx/backend.h"

#include "core/endian.h"
#include "core/fs.h"
#include "core/log.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <ios>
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

struct AudioOutState
{
    std::ofstream file;
    std::uint64_t frames_written = 0;
};

AudioOutState s_audio_out;

std::uint32_t DataBytes()
{
    return static_cast<std::uint32_t>(s_audio_out.frames_written * kChannels *
                                      sizeof(std::int16_t));
}

void WriteHeader(std::uint32_t data_bytes)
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
    s_audio_out.file.seekp(0, std::ios::beg);
    s_audio_out.file.write(reinterpret_cast<const char*>(header.data()),
                           static_cast<std::streamsize>(header.size()));
}

void WriteAudioTap(const std::int16_t* samples, int frames, [[maybe_unused]] void* userdata)
{
    if (!s_audio_out.file.is_open() || samples == nullptr || frames <= 0)
    {
        return;
    }
    const std::uint64_t prev_bucket = s_audio_out.frames_written / kHeaderRefreshFrames;
    s_audio_out.file.seekp(0, std::ios::end);
    const auto bytes = static_cast<std::streamsize>(static_cast<std::size_t>(frames) * kChannels *
                                                    sizeof(std::int16_t));
    s_audio_out.file.write(reinterpret_cast<const char*>(samples), bytes);
    s_audio_out.frames_written += static_cast<std::uint64_t>(frames);
    if (s_audio_out.frames_written / kHeaderRefreshFrames != prev_bucket)
    {
        WriteHeader(DataBytes());
        s_audio_out.file.seekp(0, std::ios::end);
    }
}

}

bool OpenAudioOut(const std::filesystem::path& wav)
{
    std::string error;
    auto stream = core::OpenBinaryOutput(wav, &error);
    if (!stream)
    {
        core::Log::Error("audio", "cannot write \"{}\": {}; no sound is recorded", wav.string(),
                         error);
        return false;
    }
    s_audio_out.file = std::move(*stream);
    s_audio_out.frames_written = 0;
    WriteHeader(0);
    psx::InitSpu();
    psx::SetAudioTap(WriteAudioTap, nullptr);
    return true;
}

void CloseAudioOut()
{
    psx::SetAudioTap(nullptr, nullptr);
    if (!s_audio_out.file.is_open())
    {
        return;
    }
    WriteHeader(DataBytes());
    s_audio_out.file.close();
}

}
