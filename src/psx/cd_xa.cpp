#include "cd_xa.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>

namespace
{
constexpr std::size_t kUserOffset = 24;
constexpr std::size_t kCodingInfoOffset = 19;
constexpr std::size_t kGroups = 18;
constexpr std::size_t kGroupBytes = 128;
constexpr std::size_t kHeaderBytes = 16;
constexpr std::size_t kHeaderBlockOffset = 4;
constexpr std::size_t kBlocks4Bit = 8;
constexpr std::size_t kBlocks8Bit = 4;
constexpr std::size_t kSamplesPerBlock = 28;
constexpr std::size_t kSampleStride = 4;

constexpr std::uint8_t kCodingStereo = 0x01;
constexpr std::uint8_t kCodingHalfRate = 0x04;
constexpr std::uint8_t kCodingBitsMask = 0x30;
constexpr std::uint8_t kCodingEightBit = 0x10;

constexpr std::size_t kRingCapacity = 32768U;
constexpr std::size_t kRingMask = kRingCapacity - 1U;
constexpr int kVolumeShift = 7;

constexpr int kNibbleMask = 0x0F;
constexpr unsigned kNibbleShift = 4U;
constexpr int kFilterMask = 3;
constexpr int kMaxRange4Bit = 12;
constexpr int kMaxRange8Bit = 8;
constexpr int kClampedRange = 9;
constexpr unsigned kAdpcmScaleShift4Bit = 12U;
constexpr unsigned kAdpcmScaleShift8Bit = 8U;
constexpr int kPredictorRound = 32;
constexpr int kPredictorShift = 6;

constexpr std::array<int, 4> kFilterNewer = {0, 60, 115, 98};
constexpr std::array<int, 4> kFilterOlder = {0, 0, -52, -55};

// 29-tap symmetric Kaiser half-band FIR (18.9 kHz -> 37.8 kHz): even arm is identity,
// odd arm holds the 14 non-zero symmetric Q15 taps (exact sum = 32768).
constexpr std::size_t kHalfBandTaps = 14;
constexpr std::size_t kHalfBandCenter = 6;
constexpr int kFirShift = 15;
constexpr int kFirRound = 1 << (kFirShift - 1);
constexpr std::array<std::int16_t, kHalfBandTaps> kHalfBandOdd = {
    34, -169, 518, -1258, 2725, -5983, 20517, 20517, -5983, 2725, -1258, 518, -169, 34,
};

// Exact 6:7 rational polyphase FIR (37.8 kHz -> 44.1 kHz): 7 output phases x 12 Q15 taps.
constexpr std::size_t kPolyPhases = 7;
constexpr std::size_t kPolyTaps = 12;
constexpr std::array<std::uint8_t, kPolyPhases> kPolyAdvance = {0, 1, 1, 1, 1, 1, 1};
constexpr std::array<std::array<std::int16_t, kPolyTaps>, kPolyPhases> kPolyTapsTable = {{
    {119, -432, 1004, -1735, 2368, 30130, 2368, -1735, 1004, -432, 119, -10},
    {-17, 157, -597, 1542, -3241, 7019, 29234, -1304, -285, 428, -240, 72},
    {-20, 172, -686, 1913, -4510, 12279, 26635, -3792, 890, -80, -64, 31},
    {-15, 147, -647, 1986, -5219, 17664, 22629, -5059, 1660, -448, 69, 1},
    {1, 69, -448, 1660, -5059, 22628, 17665, -5219, 1986, -647, 147, -15},
    {31, -64, -80, 890, -3792, 26636, 12278, -4510, 1913, -686, 172, -20},
    {72, -240, 428, -285, -1304, 29236, 7017, -3241, 1542, -597, 157, -17},
}};

struct History
{
    int newer = 0;
    int older = 0;
};

using Frame = std::array<std::int16_t, 2>;

struct XaState
{
    std::array<Frame, kRingCapacity> ring{};
    std::size_t ring_read = 0;
    std::size_t ring_count = 0;
    std::array<History, 2> history{};
    std::array<Frame, kHalfBandTaps> half_window{};
    std::array<Frame, kPolyTaps> poly_window{};
    std::size_t poly_phase = 0;
    bool poly_primed = false;
    bof3::XaVolume volume;
    bool muted = false;
};

XaState s_xa;

std::int16_t Clamp16(int value)
{
    return static_cast<std::int16_t>(std::clamp<int>(
        value, std::numeric_limits<std::int16_t>::min(), std::numeric_limits<std::int16_t>::max()));
}

std::int16_t PredictSample(int scaled, std::size_t filter, History& history)
{
    const int predicted = ((history.newer * kFilterNewer[filter]) +
                           (history.older * kFilterOlder[filter]) + kPredictorRound) >>
                          kPredictorShift;
    const int value = Clamp16(scaled + predicted);
    history.older = history.newer;
    history.newer = value;
    return static_cast<std::int16_t>(value);
}

std::int16_t DecodeSample4Bit(const std::uint8_t* group, std::size_t block, std::size_t index,
                              History& history)
{
    const std::uint8_t header = group[kHeaderBlockOffset + block];
    const int raw_range = header & kNibbleMask;
    const int range = raw_range > kMaxRange4Bit ? kClampedRange : raw_range;
    const auto filter = static_cast<std::size_t>((header >> kNibbleShift) & kFilterMask);
    const std::uint8_t byte = group[kHeaderBytes + (index * kSampleStride) + (block >> 1U)];
    const int nibble = (block & 1U) != 0 ? byte >> kNibbleShift : byte & kNibbleMask;
    const int scaled = static_cast<std::int16_t>(nibble << kAdpcmScaleShift4Bit) >> range;
    return PredictSample(scaled, filter, history);
}

std::int16_t DecodeSample8Bit(const std::uint8_t* group, std::size_t block, std::size_t index,
                              History& history)
{
    const std::uint8_t header = group[kHeaderBlockOffset + block];
    const int raw_range = header & kNibbleMask;
    const int range = raw_range > kMaxRange8Bit ? kClampedRange : raw_range;
    const auto filter = static_cast<std::size_t>((header >> kNibbleShift) & kFilterMask);
    const std::uint8_t byte = group[kHeaderBytes + (index * kSampleStride) + block];
    const int scaled =
        static_cast<std::int16_t>(static_cast<std::uint16_t>(byte) << kAdpcmScaleShift8Bit) >>
        range;
    return PredictSample(scaled, filter, history);
}

void PushFrame37k(XaState& state, Frame frame)
{
    if (state.ring_count == kRingCapacity)
    {
        state.ring[state.ring_read] = frame;
        state.ring_read = (state.ring_read + 1U) & kRingMask;
        return;
    }
    const std::size_t write = (state.ring_read + state.ring_count) & kRingMask;
    state.ring[write] = frame;
    ++state.ring_count;
}

Frame PopFrame37k(XaState& state)
{
    const Frame out = state.ring[state.ring_read];
    state.ring_read = (state.ring_read + 1U) & kRingMask;
    --state.ring_count;
    return out;
}

Frame FilterHalfBandOdd(const std::array<Frame, kHalfBandTaps>& window)
{
    std::array<int, 2> acc = {kFirRound, kFirRound};
    for (std::size_t i = 0; i < kHalfBandTaps; ++i)
    {
        acc[0] += window[i][0] * kHalfBandOdd[i];
        acc[1] += window[i][1] * kHalfBandOdd[i];
    }
    return {Clamp16(acc[0] >> kFirShift), Clamp16(acc[1] >> kFirShift)};
}

void PushFrame(XaState& state, Frame frame, bool half_rate)
{
    if (!half_rate)
    {
        PushFrame37k(state, frame);
        return;
    }
    std::ranges::rotate(state.half_window, state.half_window.begin() + 1);
    state.half_window[kHalfBandTaps - 1] = frame;
    PushFrame37k(state, state.half_window[kHalfBandCenter]);
    PushFrame37k(state, FilterHalfBandOdd(state.half_window));
}

std::int16_t DecodeSample(const std::uint8_t* group, std::size_t block, std::size_t index,
                          bool eight_bit, History& history)
{
    return eight_bit ? DecodeSample8Bit(group, block, index, history)
                     : DecodeSample4Bit(group, block, index, history);
}

void DecodeStereo(XaState& state, const std::uint8_t* user, bool eight_bit, bool half_rate)
{
    const std::size_t blocks = eight_bit ? kBlocks8Bit : kBlocks4Bit;
    const std::size_t pairs = blocks / 2;
    std::array<std::int16_t, (kBlocks4Bit / 2) * kSamplesPerBlock> left{};
    std::array<std::int16_t, (kBlocks4Bit / 2) * kSamplesPerBlock> right{};
    for (std::size_t g = 0; g < kGroups; ++g)
    {
        const std::uint8_t* group = user + (g * kGroupBytes);
        for (std::size_t block = 0; block < blocks; ++block)
        {
            auto& target = (block & 1U) != 0 ? right : left;
            const std::size_t base = (block >> 1U) * kSamplesPerBlock;
            for (std::size_t n = 0; n < kSamplesPerBlock; ++n)
            {
                target[base + n] =
                    DecodeSample(group, block, n, eight_bit, state.history[block & 1U]);
            }
        }
        const std::size_t count = pairs * kSamplesPerBlock;
        for (std::size_t i = 0; i < count; ++i)
        {
            PushFrame(state, {left[i], right[i]}, half_rate);
        }
    }
}

void DecodeMono(XaState& state, const std::uint8_t* user, bool eight_bit, bool half_rate)
{
    const std::size_t blocks = eight_bit ? kBlocks8Bit : kBlocks4Bit;
    for (std::size_t g = 0; g < kGroups; ++g)
    {
        const std::uint8_t* group = user + (g * kGroupBytes);
        for (std::size_t block = 0; block < blocks; ++block)
        {
            for (std::size_t n = 0; n < kSamplesPerBlock; ++n)
            {
                const std::int16_t s = DecodeSample(group, block, n, eight_bit, state.history[0]);
                PushFrame(state, {s, s}, half_rate);
            }
        }
    }
}

bool AdvancePolyWindow(XaState& xa)
{
    if (!xa.poly_primed)
    {
        if (xa.ring_count < kPolyTaps)
        {
            return false;
        }
        for (std::size_t i = 0; i < kPolyTaps; ++i)
        {
            xa.poly_window[i] = PopFrame37k(xa);
        }
        xa.poly_primed = true;
        xa.poly_phase = 0;
        return true;
    }
    if (kPolyAdvance[xa.poly_phase] == 0)
    {
        return true;
    }
    if (xa.ring_count == 0U)
    {
        return false;
    }
    std::ranges::rotate(xa.poly_window, xa.poly_window.begin() + 1);
    xa.poly_window[kPolyTaps - 1] = PopFrame37k(xa);
    return true;
}

Frame ApplyPolyphase(const std::array<Frame, kPolyTaps>& window, std::size_t phase)
{
    const auto& taps = kPolyTapsTable[phase];
    std::array<int, 2> acc = {kFirRound, kFirRound};
    for (std::size_t i = 0; i < kPolyTaps; ++i)
    {
        acc[0] += window[i][0] * taps[i];
        acc[1] += window[i][1] * taps[i];
    }
    return {Clamp16(acc[0] >> kFirShift), Clamp16(acc[1] >> kFirShift)};
}

}

namespace bof3
{
void XaReset()
{
    s_xa.ring_read = 0;
    s_xa.ring_count = 0;
    s_xa.history = {};
    s_xa.half_window = {};
    s_xa.poly_window = {};
    s_xa.poly_phase = 0;
    s_xa.poly_primed = false;
}

void XaPlay(const std::uint8_t* raw_sector)
{
    const std::uint8_t coding = raw_sector[kCodingInfoOffset];
    const bool eight_bit = (coding & kCodingBitsMask) == kCodingEightBit;
    const bool half_rate = (coding & kCodingHalfRate) != 0;
    if ((coding & kCodingStereo) != 0)
    {
        DecodeStereo(s_xa, raw_sector + kUserOffset, eight_bit, half_rate);
    }
    else
    {
        DecodeMono(s_xa, raw_sector + kUserOffset, eight_bit, half_rate);
    }
}

void XaSetVolume(const XaVolume& volume)
{
    s_xa.volume = volume;
}

void XaSetMute(bool mute)
{
    s_xa.muted = mute;
}

std::size_t XaPullSamples(std::int16_t* out, std::size_t num_frames)
{
    XaState& xa = s_xa;
    std::size_t written = 0;
    while (written < num_frames && AdvancePolyWindow(xa))
    {
        const Frame sample = ApplyPolyphase(xa.poly_window, xa.poly_phase);
        xa.poly_phase = (xa.poly_phase + 1) % kPolyPhases;
        const XaVolume& v = xa.volume;
        out[written * 2] =
            xa.muted ? std::int16_t{0}
                     : Clamp16(((sample[0] * v.left_to_left) + (sample[1] * v.right_to_left)) >>
                               kVolumeShift);
        out[(written * 2) + 1] =
            xa.muted ? std::int16_t{0}
                     : Clamp16(((sample[0] * v.left_to_right) + (sample[1] * v.right_to_right)) >>
                               kVolumeShift);
        ++written;
    }
    return written;
}

}

// NOLINTBEGIN(readability-identifier-naming)
extern "C" std::size_t Psyz_CdPullSamples(short* out, std::size_t num_frames)
{
    return bof3::XaPullSamples(out, num_frames);
}

// NOLINTEND(readability-identifier-naming)
