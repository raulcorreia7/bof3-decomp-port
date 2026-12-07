#include "audio_out.h"

#include "core/log.h"

#include <psyz/spu.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <filesystem>

namespace bof3 {
namespace {
constexpr std::uint32_t kSampleRate = 44100;
constexpr std::uint64_t kFrameRateNum = 60000;
constexpr std::uint64_t kFrameRateDen = 1001;
constexpr std::uint16_t kChannels = 2;
constexpr std::uint16_t kBitsPerSample = 16;
constexpr std::uint32_t kHeaderSize = 44;
constexpr int kChunkFrames = 1024;
constexpr std::uint64_t kHeaderRefreshVsyncs = 60;

std::FILE* g_file = nullptr;
std::uint64_t g_vsyncs = 0;
std::uint64_t g_frames_written = 0;

void Put32(std::uint8_t* at, std::uint32_t value) {
    for (int i = 0; i < 4; ++i) {
        at[i] = static_cast<std::uint8_t>(value >> (8 * i));
    }
}

void Put16(std::uint8_t* at, std::uint16_t value) {
    at[0] = static_cast<std::uint8_t>(value);
    at[1] = static_cast<std::uint8_t>(value >> 8);
}

std::uint32_t DataBytes() {
    return static_cast<std::uint32_t>(g_frames_written * kChannels * sizeof(short));
}

void WriteHeader(std::uint32_t data_bytes) {
    std::array<std::uint8_t, kHeaderSize> h = {'R', 'I', 'F', 'F', 0,   0,  0, 0, 'W', 'A', 'V',
                                               'E', 'f', 'm', 't', ' ', 16, 0, 0, 0,   1,   0};
    constexpr std::uint16_t kBlockAlign = kChannels * kBitsPerSample / 8;
    Put32(&h[4], kHeaderSize - 8 + data_bytes);
    Put16(&h[22], kChannels);
    Put32(&h[24], kSampleRate);
    Put32(&h[28], kSampleRate * kBlockAlign);
    Put16(&h[32], kBlockAlign);
    Put16(&h[34], kBitsPerSample);
    h[36] = 'd';
    h[37] = 'a';
    h[38] = 't';
    h[39] = 'a';
    Put32(&h[40], data_bytes);
    std::fseek(g_file, 0, SEEK_SET);
    std::fwrite(h.data(), 1, h.size(), g_file);
}
}

bool OpenAudioOut(const std::filesystem::path& wav) {
    g_file = std::fopen(wav.string().c_str(), "wb");
    if (!g_file) {
        Log::Error("audio", "cannot write \"{}\"; no sound is recorded", wav.string());
        return false;
    }
    WriteHeader(0);
    Psyz_SpuInit();
    return true;
}

void PumpAudioOut(std::uint64_t vsyncs) {
    if (!g_file || vsyncs == 0) {
        return;
    }
    const std::uint64_t prev_bucket = g_vsyncs / kHeaderRefreshVsyncs;
    g_vsyncs += vsyncs;
    const std::uint64_t due = g_vsyncs * kSampleRate * kFrameRateDen / kFrameRateNum;
    std::array<short, kChunkFrames * kChannels> buffer{};
    std::fseek(g_file, 0, SEEK_END);
    while (g_frames_written < due) {
        const auto frames =
            static_cast<int>(std::min<std::uint64_t>(kChunkFrames, due - g_frames_written));
        Psyz_SpuPullSamples(buffer.data(), frames);
        std::fwrite(buffer.data(), sizeof(short) * kChannels, static_cast<std::size_t>(frames),
                    g_file);
        g_frames_written += static_cast<std::uint64_t>(frames);
    }
    if (g_vsyncs / kHeaderRefreshVsyncs != prev_bucket) {
        WriteHeader(DataBytes());
        std::fseek(g_file, 0, SEEK_END);
    }
}

void CloseAudioOut() {
    if (!g_file) {
        return;
    }
    WriteHeader(DataBytes());
    std::fclose(g_file);
    g_file = nullptr;
}

}
