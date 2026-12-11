#include "psx/cd_xa.h"

#include "psx/console.h"
#include "psx/psyq/_backend.h"

#include "core/bits.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <span>
#include <vector>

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

struct BlockParams
{
    int range = 0;
    int f0 = 0;
    int f1 = 0;
};

BlockParams DecodeBlockParams(const std::uint8_t* group, std::size_t block, bool eight_bit) noexcept
{
    const std::uint8_t header = group[kHeaderBlockOffset + block];
    const int raw_range = header & kNibbleMask;
    const int range =
        raw_range > (eight_bit ? kMaxRange8Bit : kMaxRange4Bit) ? kClampedRange : raw_range;
    const auto filter = static_cast<std::size_t>((header >> kNibbleShift) & kFilterMask);
    return {.range = range, .f0 = kFilterNewer[filter], .f1 = kFilterOlder[filter]};
}

std::int16_t PredictSample(int scaled, int f0, int f1, int& newer, int& older) noexcept
{
    const int predicted = ((newer * f0) + (older * f1) + kPredictorRound) >> kPredictorShift;
    const int value = core::Clamp16(scaled + predicted);
    older = newer;
    newer = value;
    return static_cast<std::int16_t>(value);
}

std::int16_t DecodeSampleWithParams(const std::uint8_t* group, std::size_t block, std::size_t index,
                                    bool eight_bit, const BlockParams& params, int& newer,
                                    int& older) noexcept
{
    const std::uint8_t byte =
        group[kHeaderBytes + (index * kSampleStride) + (eight_bit ? block : (block >> 1U))];
    const int raw = eight_bit
                        ? static_cast<int>(static_cast<std::uint16_t>(byte) << kAdpcmScaleShift8Bit)
                        : (((block & 1U) != 0U ? byte >> kNibbleShift : byte & kNibbleMask)
                           << kAdpcmScaleShift4Bit);
    return PredictSample(static_cast<std::int16_t>(raw) >> params.range, params.f0, params.f1,
                         newer, older);
}

template <std::size_t N>
std::array<std::int16_t, 2>
ApplyFirLinear(const std::array<std::array<std::int16_t, 2>, N * 2U>& window, std::size_t pos,
               const std::array<std::int16_t, N>& taps) noexcept
{
    const auto* const src = &window[pos];
    int acc0 = kFirRound;
    int acc1 = kFirRound;
    for (std::size_t i = 0U; i < N; ++i)
    {
        const int t = taps[i];
        acc0 += src[i][0] * t;
        acc1 += src[i][1] * t;
    }
    return {core::Clamp16(acc0 >> kFirShift), core::Clamp16(acc1 >> kFirShift)};
}

std::array<std::int16_t, 2> ApplyFirSymmetric(
    const std::array<std::array<std::int16_t, 2>, XaDecoder::kHalfBandTaps * 2U>& window,
    std::size_t pos, const std::array<std::int16_t, XaDecoder::kHalfBandTaps>& taps) noexcept
{
    constexpr std::size_t kHalf = XaDecoder::kHalfBandTaps / 2U;
    const auto* const src = &window[pos];
    int acc0 = kFirRound;
    int acc1 = kFirRound;
    for (std::size_t i = 0U; i < kHalf; ++i)
    {
        const std::size_t j = XaDecoder::kHalfBandTaps - 1U - i;
        const int t = taps[i];
        acc0 += (src[i][0] + src[j][0]) * t;
        acc1 += (src[i][1] + src[j][1]) * t;
    }
    return {core::Clamp16(acc0 >> kFirShift), core::Clamp16(acc1 >> kFirShift)};
}

constexpr std::size_t kStereoHistoryWords = 4U;
constexpr std::size_t kVolumeWordCount = 4U;

struct XaSnapshotPod
{
    std::array<std::array<std::int16_t, 2>, XaDecoder::kRingCapacity> ring{};
    std::uint32_t ring_read = 0U;
    std::uint32_t ring_count = 0U;
    std::array<int, kStereoHistoryWords> history{};
    std::array<std::array<std::int16_t, 2>, XaDecoder::kHalfBandTaps * 2U> half_window{};
    std::uint32_t half_pos = 0U;
    std::array<std::array<std::int16_t, 2>, XaDecoder::kPolyTaps * 2U> poly_window{};
    std::uint32_t poly_pos = 0U;
    std::uint32_t poly_phase = 0U;
    std::uint8_t poly_primed = 0U;
    std::uint8_t muted = 0U;
    std::uint8_t had_audio = 0U;
    std::uint8_t pad = 0U;
    XaVolume target_vol{};
    std::array<float, kVolumeWordCount> cur_vol{};
    std::array<int, kVolumeWordCount> cur_vol_i{};
    std::array<float, kVolumeWordCount> vol_step{};
    std::uint32_t vol_ramp_rem = 0U;
    std::array<std::int16_t, 2> last_out{};
    std::array<std::int16_t, 2> decay_anchor{};
    std::uint32_t decay_rem = 0U;
};

}

void XaDecoder::FlushStream()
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

void XaDecoder::Reset()
{
    FlushStream();
    m_target_vol = {};
    m_cur_vol = {
        static_cast<float>(kXaUnityVolume),
        0.0F,
        static_cast<float>(kXaUnityVolume),
        0.0F,
    };
    m_cur_vol_i = {
        kXaUnityVolume,
        0,
        kXaUnityVolume,
        0,
    };
    m_vol_step = {};
    m_vol_ramp_rem = 0U;
    m_muted = false;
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
    return ApplyFirSymmetric(m_half_window, m_half_pos, kHalfBandOdd);
}

void XaDecoder::PushFrame(Frame frame, bool half_rate)
{
    if (!half_rate)
    {
        PushFrame37k(frame);
        return;
    }
    m_half_window[m_half_pos] = frame;
    m_half_window[m_half_pos + kHalfBandTaps] = frame;
    if (++m_half_pos == kHalfBandTaps)
    {
        m_half_pos = 0U;
    }
    PushFrame37k(m_half_window[m_half_pos + kHalfBandCenter]);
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
            const BlockParams bp = DecodeBlockParams(group, block, eight_bit);
            int newer = hist.newer;
            int older = hist.older;
            for (std::size_t n = 0U; n < kSamplesPerBlock; ++n)
            {
                target[base + n] =
                    DecodeSampleWithParams(group, block, n, eight_bit, bp, newer, older);
            }
            hist.newer = newer;
            hist.older = older;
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
            const BlockParams bp = DecodeBlockParams(group, block, eight_bit);
            int newer = m_history[0].newer;
            int older = m_history[0].older;
            for (std::size_t n = 0U; n < kSamplesPerBlock; ++n)
            {
                const std::int16_t s =
                    DecodeSampleWithParams(group, block, n, eight_bit, bp, newer, older);
                PushFrame({s, s}, half_rate);
            }
            m_history[0].newer = newer;
            m_history[0].older = older;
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
            const Frame f = PopFrame37k();
            m_poly_window[i] = f;
            m_poly_window[i + kPolyTaps] = f;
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
    const Frame f = PopFrame37k();
    m_poly_window[m_poly_pos] = f;
    m_poly_window[m_poly_pos + kPolyTaps] = f;
    if (++m_poly_pos == kPolyTaps)
    {
        m_poly_pos = 0U;
    }
    return true;
}

XaDecoder::Frame XaDecoder::ApplyPolyphase() const
{
    return ApplyFirLinear(m_poly_window, m_poly_pos, kPolyTapsTable[m_poly_phase]);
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
        m_cur_vol_i[i] = core::RoundAwayFromZero(m_cur_vol[i]);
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
        core::Clamp16(((sample[0] * ll) + (sample[1] * rl)) >> kVolumeShift),
        core::Clamp16(((sample[0] * lr) + (sample[1] * rr)) >> kVolumeShift),
    };
}

std::size_t XaDecoder::PullSamples(std::int16_t* out, std::size_t num_frames)
{
    std::size_t written = 0U;
    while (written < num_frames && AdvancePolyWindow())
    {
        const Frame sample = ApplyPolyphase();
        if (++m_poly_phase == kPolyPhases)
        {
            m_poly_phase = 0U;
        }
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

std::size_t XaDecoder::SnapshotSize() noexcept
{
    return sizeof(XaSnapshotPod);
}

bool XaDecoder::CaptureSnapshot(std::vector<std::uint8_t>& out) const
{
    auto pod = std::make_unique<XaSnapshotPod>();
    pod->ring = m_ring;
    pod->ring_read = static_cast<std::uint32_t>(m_ring_read);
    pod->ring_count = static_cast<std::uint32_t>(m_ring_count);
    pod->history = {m_history[0].newer, m_history[0].older, m_history[1].newer, m_history[1].older};
    pod->half_window = m_half_window;
    pod->half_pos = static_cast<std::uint32_t>(m_half_pos);
    pod->poly_window = m_poly_window;
    pod->poly_pos = static_cast<std::uint32_t>(m_poly_pos);
    pod->poly_phase = static_cast<std::uint32_t>(m_poly_phase);
    pod->poly_primed = static_cast<std::uint8_t>(m_poly_primed ? 1U : 0U);
    pod->muted = static_cast<std::uint8_t>(m_muted ? 1U : 0U);
    pod->had_audio = static_cast<std::uint8_t>(m_had_audio ? 1U : 0U);
    pod->target_vol = m_target_vol;
    pod->cur_vol = m_cur_vol;
    pod->cur_vol_i = m_cur_vol_i;
    pod->vol_step = m_vol_step;
    pod->vol_ramp_rem = static_cast<std::uint32_t>(m_vol_ramp_rem);
    pod->last_out = m_last_out;
    pod->decay_anchor = m_decay_anchor;
    pod->decay_rem = static_cast<std::uint32_t>(m_decay_rem);
    out.resize(sizeof(*pod));
    std::memcpy(out.data(), pod.get(), sizeof(*pod));
    return true;
}

bool XaDecoder::RestoreSnapshot(std::span<const std::uint8_t> data)
{
    if (data.size() != sizeof(XaSnapshotPod))
    {
        return false;
    }
    auto pod = std::make_unique<XaSnapshotPod>();
    std::memcpy(pod.get(), data.data(), sizeof(*pod));
    if (pod->ring_read >= kRingCapacity || pod->ring_count > kRingCapacity ||
        pod->half_pos >= kHalfBandTaps || pod->poly_pos >= kPolyTaps ||
        pod->poly_phase >= kPolyPhases)
    {
        return false;
    }
    m_ring = pod->ring;
    m_ring_read = pod->ring_read;
    m_ring_count = pod->ring_count;
    m_history[0] = {.newer = pod->history[0], .older = pod->history[1]};
    m_history[1] = {.newer = pod->history[2], .older = pod->history[kStereoHistoryWords - 1U]};
    m_half_window = pod->half_window;
    m_half_pos = pod->half_pos;
    m_poly_window = pod->poly_window;
    m_poly_pos = pod->poly_pos;
    m_poly_phase = pod->poly_phase;
    m_poly_primed = pod->poly_primed != 0U;
    m_muted = pod->muted != 0U;
    m_had_audio = pod->had_audio != 0U;
    m_target_vol = pod->target_vol;
    m_cur_vol = pod->cur_vol;
    m_cur_vol_i = pod->cur_vol_i;
    m_vol_step = pod->vol_step;
    m_vol_ramp_rem = pod->vol_ramp_rem;
    m_last_out = pod->last_out;
    m_decay_anchor = pod->decay_anchor;
    m_decay_rem = pod->decay_rem;
    return true;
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
