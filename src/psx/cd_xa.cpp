#include "psx/cd_xa.h"

#include "psx/console.h"
#include "psx/psyq/_backend.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>

namespace psx
{
namespace
{
constexpr std::size_t kUserOffset = 24U;
constexpr std::size_t kCodingInfoOffset = 19U;
constexpr std::size_t kGroups = 18U;
constexpr std::size_t kGroupBytes = 128U;
constexpr std::size_t kHeaderBytes = 16U;
constexpr std::size_t kHeaderBlockOffset = 4U;
constexpr std::size_t kBlocks4Bit = 8U;
constexpr std::size_t kBlocks8Bit = 4U;
constexpr std::size_t kSamplesPerBlock = 28U;
constexpr std::size_t kSampleStride = 4U;

constexpr std::uint8_t kCodingStereo = 0x01U;
constexpr std::uint8_t kCodingHalfRate = 0x04U;
constexpr std::uint8_t kCodingBitsMask = 0x30U;
constexpr std::uint8_t kCodingEightBit = 0x10U;

constexpr std::size_t kRingMask = XaDecoder::kRingCapacity - 1U;
constexpr int kVolumeShift = 7;
constexpr std::size_t kVolumeRampSamples = 32U;
constexpr std::size_t kUnderrunDecaySamples = 64U;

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
constexpr std::size_t kHalfBandCenter = 6U;
constexpr int kFirShift = 15;
constexpr int kFirRound = 1 << (kFirShift - 1);
constexpr std::array<std::int16_t, XaDecoder::kHalfBandTaps> kHalfBandOdd = {
    34, -169, 518, -1258, 2725, -5983, 20517, 20517, -5983, 2725, -1258, 518, -169, 34,
};

// Exact 6:7 rational polyphase FIR (37.8 kHz -> 44.1 kHz): 7 output phases x 12 Q15 taps.
// Monotonic +6/7 input samples per output sample across all 7 phases.
constexpr std::size_t kPolyPhases = 7U;
constexpr std::array<std::uint8_t, kPolyPhases> kPolyAdvance = {1, 0, 1, 1, 1, 1, 1};
constexpr std::array<std::array<std::int16_t, XaDecoder::kPolyTaps>, kPolyPhases> kPolyTapsTable = {
    {
        {119, -432, 1004, -1735, 2368, 30130, 2368, -1735, 1004, -432, 119, -10},
        {-17, 157, -597, 1542, -3241, 7019, 29234, -1304, -285, 428, -240, 72},
        {-20, 172, -686, 1913, -4510, 12279, 26635, -3792, 890, -80, -64, 31},
        {-15, 147, -647, 1986, -5219, 17664, 22629, -5059, 1660, -448, 69, 1},
        {1, 69, -448, 1660, -5059, 22628, 17665, -5219, 1986, -647, 147, -15},
        {31, -64, -80, 890, -3792, 26636, 12278, -4510, 1913, -686, 172, -20},
        {72, -240, 428, -285, -1304, 29236, 7017, -3241, 1542, -597, 157, -17},
    }};

int RoundAwayFromZero(float value) noexcept
{
    const double d = static_cast<double>(value);
    constexpr double kHalf = 0.5;
    return static_cast<int>(d + ((d >= 0.0) ? kHalf : -kHalf));
}

std::int16_t Clamp16(int value)
{
    return static_cast<std::int16_t>(std::clamp<int>(
        value, std::numeric_limits<std::int16_t>::min(), std::numeric_limits<std::int16_t>::max()));
}

std::int16_t PredictSample(int scaled, std::size_t filter, int& newer, int& older)
{
    const int predicted =
        ((newer * kFilterNewer[filter]) + (older * kFilterOlder[filter]) + kPredictorRound) >>
        kPredictorShift;
    const int value = Clamp16(scaled + predicted);
    older = newer;
    newer = value;
    return static_cast<std::int16_t>(value);
}

std::int16_t DecodeSample4Bit(const std::uint8_t* group, std::size_t block, std::size_t index,
                              int& newer, int& older)
{
    const std::uint8_t header = group[kHeaderBlockOffset + block];
    const int raw_range = header & kNibbleMask;
    const int range = raw_range > kMaxRange4Bit ? kClampedRange : raw_range;
    const auto filter = static_cast<std::size_t>((header >> kNibbleShift) & kFilterMask);
    const std::uint8_t byte = group[kHeaderBytes + (index * kSampleStride) + (block >> 1U)];
    const int nibble = (block & 1U) != 0U ? byte >> kNibbleShift : byte & kNibbleMask;
    const int scaled = static_cast<std::int16_t>(nibble << kAdpcmScaleShift4Bit) >> range;
    return PredictSample(scaled, filter, newer, older);
}

std::int16_t DecodeSample8Bit(const std::uint8_t* group, std::size_t block, std::size_t index,
                              int& newer, int& older)
{
    const std::uint8_t header = group[kHeaderBlockOffset + block];
    const int raw_range = header & kNibbleMask;
    const int range = raw_range > kMaxRange8Bit ? kClampedRange : raw_range;
    const auto filter = static_cast<std::size_t>((header >> kNibbleShift) & kFilterMask);
    const std::uint8_t byte = group[kHeaderBytes + (index * kSampleStride) + block];
    const int scaled =
        static_cast<std::int16_t>(static_cast<std::uint16_t>(byte) << kAdpcmScaleShift8Bit) >>
        range;
    return PredictSample(scaled, filter, newer, older);
}

std::int16_t DecodeSample(const std::uint8_t* group, std::size_t block, std::size_t index,
                          bool eight_bit, int& newer, int& older)
{
    return eight_bit ? DecodeSample8Bit(group, block, index, newer, older)
                     : DecodeSample4Bit(group, block, index, newer, older);
}

}

void XaDecoder::Reset()
{
    m_ring_read = 0U;
    m_ring_count = 0U;
    m_history = {};
    m_half_window = {};
    m_half_pos = 0U;
    m_poly_window = {};
    m_poly_pos = 0U;
    m_poly_phase = 0U;
    m_poly_primed = false;
    m_last_out = {};
    m_decay_anchor = {};
    m_decay_rem = 0U;
    m_had_audio = false;
}

void XaDecoder::PushFrame37k(Frame frame)
{
    if (m_ring_count == kRingCapacity)
    {
        m_ring[m_ring_read] = frame;
        m_ring_read = (m_ring_read + 1U) & kRingMask;
        return;
    }
    const std::size_t write = (m_ring_read + m_ring_count) & kRingMask;
    m_ring[write] = frame;
    ++m_ring_count;
}

XaDecoder::Frame XaDecoder::PopFrame37k()
{
    const Frame out = m_ring[m_ring_read];
    m_ring_read = (m_ring_read + 1U) & kRingMask;
    --m_ring_count;
    return out;
}

XaDecoder::Frame XaDecoder::FilterHalfBandOdd() const
{
    std::array<int, 2> acc = {kFirRound, kFirRound};
    for (std::size_t i = 0U; i < kHalfBandTaps; ++i)
    {
        const Frame& f = m_half_window[(m_half_pos + i) % kHalfBandTaps];
        acc[0] += f[0] * kHalfBandOdd[i];
        acc[1] += f[1] * kHalfBandOdd[i];
    }
    return {Clamp16(acc[0] >> kFirShift), Clamp16(acc[1] >> kFirShift)};
}

void XaDecoder::PushFrame(Frame frame, bool half_rate)
{
    if (!half_rate)
    {
        PushFrame37k(frame);
        return;
    }
    m_half_window[m_half_pos] = frame;
    m_half_pos = (m_half_pos + 1U) % kHalfBandTaps;
    PushFrame37k(m_half_window[(m_half_pos + kHalfBandCenter) % kHalfBandTaps]);
    PushFrame37k(FilterHalfBandOdd());
}

void XaDecoder::DecodeStereo(const std::uint8_t* user, bool eight_bit, bool half_rate)
{
    const std::size_t blocks = eight_bit ? kBlocks8Bit : kBlocks4Bit;
    const std::size_t pairs = blocks / 2U;
    std::array<std::int16_t, (kBlocks4Bit / 2U) * kSamplesPerBlock> left{};
    std::array<std::int16_t, (kBlocks4Bit / 2U) * kSamplesPerBlock> right{};
    for (std::size_t g = 0U; g < kGroups; ++g)
    {
        const std::uint8_t* group = user + (g * kGroupBytes);
        for (std::size_t block = 0U; block < blocks; ++block)
        {
            auto& target = (block & 1U) != 0U ? right : left;
            const std::size_t base = (block >> 1U) * kSamplesPerBlock;
            History& hist = m_history[block & 1U];
            for (std::size_t n = 0U; n < kSamplesPerBlock; ++n)
            {
                target[base + n] = DecodeSample(group, block, n, eight_bit, hist.newer, hist.older);
            }
        }
        const std::size_t count = pairs * kSamplesPerBlock;
        for (std::size_t i = 0U; i < count; ++i)
        {
            PushFrame({left[i], right[i]}, half_rate);
        }
    }
}

void XaDecoder::DecodeMono(const std::uint8_t* user, bool eight_bit, bool half_rate)
{
    const std::size_t blocks = eight_bit ? kBlocks8Bit : kBlocks4Bit;
    for (std::size_t g = 0U; g < kGroups; ++g)
    {
        const std::uint8_t* group = user + (g * kGroupBytes);
        for (std::size_t block = 0U; block < blocks; ++block)
        {
            for (std::size_t n = 0U; n < kSamplesPerBlock; ++n)
            {
                const std::int16_t s = DecodeSample(group, block, n, eight_bit, m_history[0].newer,
                                                    m_history[0].older);
                PushFrame({s, s}, half_rate);
            }
        }
    }
}

void XaDecoder::DecodeSector(const std::uint8_t* raw_sector)
{
    const std::uint8_t coding = raw_sector[kCodingInfoOffset];
    const bool eight_bit = (coding & kCodingBitsMask) == kCodingEightBit;
    const bool half_rate = (coding & kCodingHalfRate) != 0U;
    if ((coding & kCodingStereo) != 0U)
    {
        DecodeStereo(raw_sector + kUserOffset, eight_bit, half_rate);
    }
    else
    {
        DecodeMono(raw_sector + kUserOffset, eight_bit, half_rate);
    }
}

void XaDecoder::SetVolume(const XaVolume& volume)
{
    m_target_vol = volume;
    const std::array<float, 4> target = {
        static_cast<float>(volume.left_to_left),
        static_cast<float>(volume.left_to_right),
        static_cast<float>(volume.right_to_right),
        static_cast<float>(volume.right_to_left),
    };
    const float inv = 1.0F / static_cast<float>(kVolumeRampSamples);
    for (std::size_t i = 0U; i < target.size(); ++i)
    {
        m_vol_step[i] = (target[i] - m_cur_vol[i]) * inv;
    }
    m_vol_ramp_rem = kVolumeRampSamples;
}

void XaDecoder::SetMute(bool mute)
{
    m_muted = mute;
}

bool XaDecoder::AdvancePolyWindow()
{
    if (!m_poly_primed)
    {
        if (m_ring_count < kPolyTaps)
        {
            return false;
        }
        for (std::size_t i = 0U; i < kPolyTaps; ++i)
        {
            m_poly_window[i] = PopFrame37k();
        }
        m_poly_pos = 0U;
        m_poly_primed = true;
        m_poly_phase = 0U;
        return true;
    }
    if (kPolyAdvance[m_poly_phase] == 0U)
    {
        return true;
    }
    if (m_ring_count == 0U)
    {
        return false;
    }
    m_poly_window[m_poly_pos] = PopFrame37k();
    m_poly_pos = (m_poly_pos + 1U) % kPolyTaps;
    return true;
}

XaDecoder::Frame XaDecoder::ApplyPolyphase() const
{
    const auto& taps = kPolyTapsTable[m_poly_phase];
    std::array<int, 2> acc = {kFirRound, kFirRound};
    for (std::size_t i = 0U; i < kPolyTaps; ++i)
    {
        const Frame& f = m_poly_window[(m_poly_pos + i) % kPolyTaps];
        acc[0] += f[0] * taps[i];
        acc[1] += f[1] * taps[i];
    }
    return {Clamp16(acc[0] >> kFirShift), Clamp16(acc[1] >> kFirShift)};
}

void XaDecoder::StepVolumeRamp()
{
    if (m_vol_ramp_rem == 0U)
    {
        return;
    }
    --m_vol_ramp_rem;
    if (m_vol_ramp_rem == 0U)
    {
        m_cur_vol_i = {
            m_target_vol.left_to_left,
            m_target_vol.left_to_right,
            m_target_vol.right_to_right,
            m_target_vol.right_to_left,
        };
        m_cur_vol = {
            static_cast<float>(m_target_vol.left_to_left),
            static_cast<float>(m_target_vol.left_to_right),
            static_cast<float>(m_target_vol.right_to_right),
            static_cast<float>(m_target_vol.right_to_left),
        };
        return;
    }
    for (std::size_t i = 0U; i < m_cur_vol.size(); ++i)
    {
        m_cur_vol[i] += m_vol_step[i];
        m_cur_vol_i[i] = RoundAwayFromZero(m_cur_vol[i]);
    }
}

XaDecoder::Frame XaDecoder::MixSample(Frame sample)
{
    StepVolumeRamp();
    if (m_muted)
    {
        return {0, 0};
    }
    const int ll = m_cur_vol_i[0];
    const int lr = m_cur_vol_i[1];
    const int rr = m_cur_vol_i[2];
    const int rl = m_cur_vol_i[3];
    return {
        Clamp16(((sample[0] * ll) + (sample[1] * rl)) >> kVolumeShift),
        Clamp16(((sample[0] * lr) + (sample[1] * rr)) >> kVolumeShift),
    };
}

std::size_t XaDecoder::PullSamples(std::int16_t* out, std::size_t num_frames)
{
    std::size_t written = 0U;
    while (written < num_frames && AdvancePolyWindow())
    {
        const Frame sample = ApplyPolyphase();
        m_poly_phase = (m_poly_phase + 1U) % kPolyPhases;
        const Frame mixed = MixSample(sample);
        out[written * 2U] = mixed[0];
        out[(written * 2U) + 1U] = mixed[1];
        m_last_out = mixed;
        m_had_audio = true;
        m_decay_rem = 0U;
        ++written;
    }
    if (written < num_frames && m_had_audio && (m_last_out[0] != 0 || m_last_out[1] != 0))
    {
        m_decay_anchor = m_last_out;
        m_decay_rem = kUnderrunDecaySamples;
        m_had_audio = false;
    }
    while (written < num_frames && m_decay_rem > 0U)
    {
        const int num = static_cast<int>(m_decay_rem - 1U);
        constexpr int kDen = static_cast<int>(kUnderrunDecaySamples);
        const Frame decayed = {
            static_cast<std::int16_t>((static_cast<int>(m_decay_anchor[0]) * num) / kDen),
            static_cast<std::int16_t>((static_cast<int>(m_decay_anchor[1]) * num) / kDen),
        };
        out[written * 2U] = decayed[0];
        out[(written * 2U) + 1U] = decayed[1];
        m_last_out = decayed;
        --m_decay_rem;
        ++written;
    }
    return written;
}

void XaReset()
{
    ActiveConsole()->xa.Reset();
}

void XaPlay(const std::uint8_t* raw_sector)
{
    ActiveConsole()->xa.DecodeSector(raw_sector);
}

void XaSetVolume(const XaVolume& volume)
{
    ActiveConsole()->xa.SetVolume(volume);
}

void XaSetMute(bool mute)
{
    ActiveConsole()->xa.SetMute(mute);
}

std::size_t XaPullSamples(std::int16_t* out, std::size_t num_frames)
{
    return ActiveConsole()->xa.PullSamples(out, num_frames);
}

}

// NOLINTBEGIN(readability-identifier-naming)
extern "C" std::size_t PsxBackend_CdPullSamples(short* out, std::size_t num_frames)
{
    return psx::XaPullSamples(out, num_frames);
}

// NOLINTEND(readability-identifier-naming)
