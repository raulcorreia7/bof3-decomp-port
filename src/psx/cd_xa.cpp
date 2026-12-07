#include "cd_xa.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <limits>

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    void Psyz_AudioLock(void);
    void Psyz_AudioUnlock(void);
}

// NOLINTEND(readability-identifier-naming)

namespace
{
constexpr std::size_t kUserOffset = 24;
constexpr std::size_t kCodingInfoOffset = 19;
constexpr int kGroups = 18;
constexpr int kGroupBytes = 128;
constexpr int kBlocks = 8;
constexpr int kSamplesPerBlock = 28;
constexpr int kHeaderBytes = 16;
constexpr int kHeaderBlockOffset = 4;
constexpr int kFramesPerStereoSector = kGroups * (kBlocks / 2) * kSamplesPerBlock;
constexpr std::uint8_t kCodingStereo = 0x01;
constexpr std::uint8_t kCodingHalfRate = 0x04;
constexpr std::uint8_t kCodingEightBit = 0x30;
constexpr std::uint32_t kInputRate = 37800;
constexpr std::uint32_t kOutputRate = 44100;
constexpr unsigned kPhaseShift = 16U;
constexpr std::uint32_t kPhaseOne = 1U << kPhaseShift;
constexpr std::uint32_t kPhaseStep = static_cast<std::uint32_t>(
    (static_cast<std::uint64_t>(kInputRate) << kPhaseShift) / kOutputRate);
constexpr std::size_t kHermiteTaps = 4;
constexpr std::uint32_t kPrimePhase = static_cast<std::uint32_t>(kHermiteTaps) * kPhaseOne;
constexpr std::size_t kMaxQueuedFrames = kInputRate;
constexpr int kVolumeShift = 7;

constexpr int kNibbleMask = 0x0F;
constexpr unsigned kNibbleShift = 4U;
constexpr int kFilterMask = 3;
constexpr std::size_t kSampleStride = 4;
constexpr unsigned kAdpcmScaleShift = 12U;
constexpr int kPredictorRound = 32;
constexpr int kPredictorShift = 6;

constexpr float kHalf = 0.5F;
constexpr float kHermiteY0Weight = 2.5F;
constexpr float kHermiteY1Weight = 2.0F;
constexpr float kHermiteDiffWeight = 1.5F;
constexpr std::size_t kTapY2 = 3;

constexpr std::array<int, 4> kFilterNewer = {0, 60, 115, 98};
constexpr std::array<int, 4> kFilterOlder = {0, 0, -52, -55};

struct History
{
    int newer = 0;
    int older = 0;
};

using Frame = std::array<std::int16_t, 2>;

struct XaState
{
    std::deque<Frame> queue;
    std::array<History, 2> history;
    std::array<Frame, kHermiteTaps> window;
    std::uint32_t phase = kPrimePhase;
    bof3::XaVolume volume;
    bool muted = false;
    bool eight_bit_reported = false;
};

XaState s_xa;

std::int16_t Clamp16(int value)
{
    return static_cast<std::int16_t>(std::clamp<int>(
        value, std::numeric_limits<std::int16_t>::min(), std::numeric_limits<std::int16_t>::max()));
}

std::int16_t DecodeSample(const std::uint8_t* group, std::size_t block, std::size_t index,
                          History& history)
{
    const std::uint8_t header = group[kHeaderBlockOffset + block];
    const int range = header & kNibbleMask;
    const auto filter = static_cast<std::size_t>((header >> kNibbleShift) & kFilterMask);
    const std::uint8_t byte = group[kHeaderBytes + (index * kSampleStride) + (block >> 1U)];
    const int nibble = (block & 1U) != 0 ? byte >> kNibbleShift : byte & kNibbleMask;
    const int sample = static_cast<std::int16_t>(nibble << kAdpcmScaleShift) >> range;
    const int predicted = ((history.newer * kFilterNewer[filter]) +
                           (history.older * kFilterOlder[filter]) + kPredictorRound) >>
                          kPredictorShift;
    const int value = Clamp16(sample + predicted);
    history.older = history.newer;
    history.newer = value;
    return static_cast<std::int16_t>(value);
}

void Push(XaState& state, Frame frame, int repeat)
{
    for (int i = 0; i < repeat; ++i)
    {
        state.queue.push_back(frame);
    }
    while (state.queue.size() > kMaxQueuedFrames)
    {
        state.queue.pop_front();
    }
}

void DecodeStereo(XaState& state, const std::uint8_t* user, int repeat)
{
    std::array<std::int16_t, kFramesPerStereoSector> left{};
    std::array<std::int16_t, kFramesPerStereoSector> right{};
    for (std::size_t g = 0; g < kGroups; ++g)
    {
        const std::uint8_t* group = user + (g * kGroupBytes);
        for (std::size_t block = 0; block < kBlocks; ++block)
        {
            auto& target = (block & 1U) != 0 ? right : left;
            const std::size_t base = ((g * (kBlocks / 2)) + (block >> 1U)) * kSamplesPerBlock;
            for (std::size_t n = 0; n < kSamplesPerBlock; ++n)
            {
                target[base + n] = DecodeSample(group, block, n, state.history[block & 1U]);
            }
        }
    }
    for (std::size_t i = 0; i < kFramesPerStereoSector; ++i)
    {
        Push(state, {left[i], right[i]}, repeat);
    }
}

void DecodeMono(XaState& state, const std::uint8_t* user, int repeat)
{
    for (std::size_t g = 0; g < kGroups; ++g)
    {
        const std::uint8_t* group = user + (g * kGroupBytes);
        for (std::size_t block = 0; block < kBlocks; ++block)
        {
            for (std::size_t n = 0; n < kSamplesPerBlock; ++n)
            {
                const std::int16_t s = DecodeSample(group, block, n, state.history[0]);
                Push(state, {s, s}, repeat);
            }
        }
    }
}

std::int16_t Hermite(const std::array<Frame, kHermiteTaps>& window, std::size_t channel,
                     std::uint32_t phase)
{
    const float t = static_cast<float>(phase) / static_cast<float>(kPhaseOne);
    const float ym1 = window[0][channel];
    const float y0 = window[1][channel];
    const float y1 = window[2][channel];
    const float y2 = window[kTapY2][channel];
    const float c1 = kHalf * (y1 - ym1);
    const float c2 = ym1 - (kHermiteY0Weight * y0) + (kHermiteY1Weight * y1) - (kHalf * y2);
    const float c3 = (kHalf * (y2 - ym1)) + (kHermiteDiffWeight * (y0 - y1));
    const float v = (((((c3 * t) + c2) * t) + c1) * t) + y0;
    return Clamp16(static_cast<int>(v >= 0 ? v + kHalf : v - kHalf));
}

}

namespace bof3
{
void XaReset()
{
    Psyz_AudioLock();
    s_xa.queue.clear();
    s_xa.history = {};
    s_xa.window = {};
    s_xa.phase = kPrimePhase;
    Psyz_AudioUnlock();
}

void XaPlay(const std::uint8_t* raw_sector)
{
    const std::uint8_t coding = raw_sector[kCodingInfoOffset];
    if ((coding & kCodingEightBit) != 0 && !s_xa.eight_bit_reported)
    {
        s_xa.eight_bit_reported = true;
        std::fprintf(stderr, "bof3: XA: 8-bit sectors are decoded as 4-bit\n");
    }
    const int repeat = (coding & kCodingHalfRate) != 0 ? 2 : 1;
    Psyz_AudioLock();
    if ((coding & kCodingStereo) != 0)
    {
        DecodeStereo(s_xa, raw_sector + kUserOffset, repeat);
    }
    else
    {
        DecodeMono(s_xa, raw_sector + kUserOffset, repeat);
    }
    Psyz_AudioUnlock();
}

void XaSetVolume(const XaVolume& volume)
{
    Psyz_AudioLock();
    s_xa.volume = volume;
    Psyz_AudioUnlock();
}

void XaSetMute(bool mute)
{
    Psyz_AudioLock();
    s_xa.muted = mute;
    Psyz_AudioUnlock();
}

}

// NOLINTBEGIN(readability-identifier-naming)
extern "C" std::size_t Psyz_CdPullSamples(short* out, std::size_t num_frames)
{
    Psyz_AudioLock();
    XaState& xa = s_xa;
    std::size_t written = 0;
    while (written < num_frames)
    {
        while (xa.phase >= kPhaseOne)
        {
            if (xa.queue.empty())
            {
                Psyz_AudioUnlock();
                return written;
            }
            std::ranges::rotate(xa.window, xa.window.begin() + 1);
            xa.window[kTapY2] = xa.queue.front();
            xa.queue.pop_front();
            xa.phase -= kPhaseOne;
        }
        const int left = Hermite(xa.window, 0, xa.phase);
        const int right = Hermite(xa.window, 1, xa.phase);
        const bof3::XaVolume& v = xa.volume;
        out[written * 2] =
            xa.muted
                ? std::int16_t{0}
                : Clamp16(((left * v.left_to_left) + (right * v.right_to_left)) >> kVolumeShift);
        out[(written * 2) + 1] =
            xa.muted
                ? std::int16_t{0}
                : Clamp16(((left * v.left_to_right) + (right * v.right_to_right)) >> kVolumeShift);
        xa.phase += kPhaseStep;
        ++written;
    }
    Psyz_AudioUnlock();
    return written;
}

// NOLINTEND(readability-identifier-naming)
