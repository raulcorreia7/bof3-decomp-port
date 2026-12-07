#include "cd_xa.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <deque>

extern "C" {
void Psyz_AudioLock(void);
void Psyz_AudioUnlock(void);
}

namespace {
constexpr std::size_t kUserOffset = 24;
constexpr std::size_t kCodingInfoOffset = 19;
constexpr int kGroups = 18;
constexpr int kGroupBytes = 128;
constexpr int kBlocks = 8;
constexpr int kSamplesPerBlock = 28;
constexpr int kHeaderBytes = 16;
constexpr int kHeaderBlockOffset = 4;
constexpr int kFramesPerStereoSector = kGroups * (kBlocks / 2) * kSamplesPerBlock;
constexpr int kFramesPerMonoSector = kGroups * kBlocks * kSamplesPerBlock;
constexpr std::uint8_t kCodingStereo = 0x01;
constexpr std::uint8_t kCodingHalfRate = 0x04;
constexpr std::uint8_t kCodingEightBit = 0x30;
constexpr std::uint32_t kInputRate = 37800;
constexpr std::uint32_t kOutputRate = 44100;
constexpr std::uint32_t kPhaseOne = 0x10000;
constexpr std::uint32_t kPhaseStep = static_cast<std::uint32_t>(
    (static_cast<std::uint64_t>(kInputRate) << 16) / kOutputRate);
constexpr std::uint32_t kPrimePhase = 4 * kPhaseOne;
constexpr std::size_t kMaxQueuedFrames = kInputRate;
constexpr int kVolumeShift = 7;
constexpr std::array<int, 4> kFilterNewer = {0, 60, 115, 98};
constexpr std::array<int, 4> kFilterOlder = {0, 0, -52, -55};

struct History {
    int newer = 0;
    int older = 0;
};

using Frame = std::array<std::int16_t, 2>;

struct State {
    std::deque<Frame> queue;
    std::array<History, 2> history;
    std::array<Frame, 4> window;
    std::uint32_t phase = kPrimePhase;
    bof3::cd::Volume volume;
    bool muted = false;
    bool eight_bit_reported = false;
};

State g_xa;

std::int16_t Clamp16(int value) {
    return static_cast<std::int16_t>(std::clamp(value, -32768, 32767));
}

std::int16_t DecodeSample(const std::uint8_t* group, int block, int index, History& history) {
    const std::uint8_t header = group[kHeaderBlockOffset + block];
    const int range = header & 0x0F;
    const int filter = (header >> 4) & 3;
    const std::uint8_t byte = group[kHeaderBytes + (index * 4) + (block >> 1)];
    const int nibble = (block & 1) != 0 ? byte >> 4 : byte & 0x0F;
    const int sample = static_cast<std::int16_t>(nibble << 12) >> range;
    const int predicted =
        ((history.newer * kFilterNewer[filter]) + (history.older * kFilterOlder[filter]) + 32) >> 6;
    const int value = Clamp16(sample + predicted);
    history.older = history.newer;
    history.newer = value;
    return static_cast<std::int16_t>(value);
}

void Push(State& state, Frame frame, int repeat) {
    for (int i = 0; i < repeat; ++i) {
        state.queue.push_back(frame);
    }
    while (state.queue.size() > kMaxQueuedFrames) {
        state.queue.pop_front();
    }
}

void DecodeStereo(State& state, const std::uint8_t* user, int repeat) {
    std::array<std::int16_t, kFramesPerStereoSector> left{};
    std::array<std::int16_t, kFramesPerStereoSector> right{};
    for (int g = 0; g < kGroups; ++g) {
        const std::uint8_t* group = user + (g * kGroupBytes);
        for (int block = 0; block < kBlocks; ++block) {
            auto& target = (block & 1) != 0 ? right : left;
            const std::size_t base =
                (static_cast<std::size_t>(g) * (kBlocks / 2) + (block >> 1)) * kSamplesPerBlock;
            for (int n = 0; n < kSamplesPerBlock; ++n) {
                target[base + n] = DecodeSample(group, block, n, state.history[block & 1]);
            }
        }
    }
    for (int i = 0; i < kFramesPerStereoSector; ++i) {
        Push(state, {left[i], right[i]}, repeat);
    }
}

void DecodeMono(State& state, const std::uint8_t* user, int repeat) {
    for (int g = 0; g < kGroups; ++g) {
        const std::uint8_t* group = user + (g * kGroupBytes);
        for (int block = 0; block < kBlocks; ++block) {
            for (int n = 0; n < kSamplesPerBlock; ++n) {
                const std::int16_t s = DecodeSample(group, block, n, state.history[0]);
                Push(state, {s, s}, repeat);
            }
        }
    }
}

std::int16_t Hermite(const std::array<Frame, 4>& window, int channel, std::uint32_t phase) {
    const float t = static_cast<float>(phase) / static_cast<float>(kPhaseOne);
    const float ym1 = window[0][channel];
    const float y0 = window[1][channel];
    const float y1 = window[2][channel];
    const float y2 = window[3][channel];
    const float c1 = 0.5F * (y1 - ym1);
    const float c2 = ym1 - (2.5F * y0) + (2.0F * y1) - (0.5F * y2);
    const float c3 = (0.5F * (y2 - ym1)) + (1.5F * (y0 - y1));
    const float v = ((((c3 * t) + c2) * t) + c1) * t + y0;
    return Clamp16(static_cast<int>(v >= 0 ? v + 0.5F : v - 0.5F));
}

}

namespace bof3::cd {
void XaReset() {
    Psyz_AudioLock();
    g_xa.queue.clear();
    g_xa.history = {};
    g_xa.window = {};
    g_xa.phase = kPrimePhase;
    Psyz_AudioUnlock();
}

void XaPlay(const std::uint8_t* raw_sector) {
    const std::uint8_t coding = raw_sector[kCodingInfoOffset];
    if ((coding & kCodingEightBit) != 0 && !g_xa.eight_bit_reported) {
        g_xa.eight_bit_reported = true;
        std::fprintf(stderr, "bof3: XA: 8-bit sectors are decoded as 4-bit\n");
    }
    const int repeat = (coding & kCodingHalfRate) != 0 ? 2 : 1;
    Psyz_AudioLock();
    if ((coding & kCodingStereo) != 0) {
        DecodeStereo(g_xa, raw_sector + kUserOffset, repeat);
    } else {
        DecodeMono(g_xa, raw_sector + kUserOffset, repeat);
    }
    Psyz_AudioUnlock();
}

void XaSetVolume(const Volume& volume) {
    Psyz_AudioLock();
    g_xa.volume = volume;
    Psyz_AudioUnlock();
}

void XaSetMute(bool mute) {
    Psyz_AudioLock();
    g_xa.muted = mute;
    Psyz_AudioUnlock();
}

}

extern "C" std::size_t Psyz_CdPullSamples(short* out, std::size_t num_frames) {
    Psyz_AudioLock();
    State& xa = g_xa;
    std::size_t written = 0;
    while (written < num_frames) {
        while (xa.phase >= kPhaseOne) {
            if (xa.queue.empty()) {
                Psyz_AudioUnlock();
                return written;
            }
            std::ranges::rotate(xa.window, xa.window.begin() + 1);
            xa.window[3] = xa.queue.front();
            xa.queue.pop_front();
            xa.phase -= kPhaseOne;
        }
        const int left = Hermite(xa.window, 0, xa.phase);
        const int right = Hermite(xa.window, 1, xa.phase);
        const bof3::cd::Volume& v = xa.volume;
        out[written * 2] = xa.muted ? 0
                                    : Clamp16(((left * v.left_to_left) + (right * v.right_to_left)) >>
                                              kVolumeShift);
        out[(written * 2) + 1] =
            xa.muted ? 0
                     : Clamp16(((left * v.left_to_right) + (right * v.right_to_right)) >>
                               kVolumeShift);
        xa.phase += kPhaseStep;
        ++written;
    }
    Psyz_AudioUnlock();
    return written;
}
