#include "psx/spu.h"

#include "psx/audio.h"
#include "psx/cd_xa.h"
#include "psx/console.h"
#include "psx/psyq/_backend.h"

#include "core/bits.h"
#include "core/endian.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <type_traits>
#include <utility>

namespace psx
{
namespace
{
constexpr std::uint32_t kRamMask = static_cast<std::uint32_t>(kSpuRamSize - 1U);
constexpr std::size_t kVoiceWindowPrefix = 3U;
constexpr std::uint32_t kBlockCounterLimit = static_cast<std::uint32_t>(kAdpcmBlockSamples) << 12U;
constexpr std::size_t kAdpcmDataBytes = 14U;
constexpr std::size_t kGaussEntries = 256U;
constexpr std::size_t kGaussRawSize = 512U;
constexpr std::size_t kGaussTaps = 4U;
constexpr std::size_t kGaussLastTap = 3U;
constexpr std::size_t kGaussHalfMask = 0xFFU;
constexpr std::size_t kGaussFullMask = 0x1FFU;
constexpr std::size_t kGaussHalfOffset = 0x100U;
constexpr std::size_t kVoiceCapture3 = 3U;
constexpr std::uint32_t kCaptureSlotV3 = 3U;
constexpr std::uint32_t kU16Mask = 0xFFFFU;
constexpr std::size_t kLoVoiceCount = 16U;
constexpr std::size_t kHiVoiceCount = 8U;
constexpr unsigned kHalfwordBits = 16U;
constexpr std::size_t kBlockMaxFrames = 256U;
constexpr std::size_t kVoiceRegStride = 8U;
constexpr std::size_t kVoiceRegBytes = 16U;
constexpr std::size_t kVoiceTableEnd = kSpuNumVoices * kVoiceRegBytes;

constexpr std::uint32_t kAddrShift = 3U;
constexpr std::uint32_t kPitchShift = 12U;
constexpr std::uint32_t kPitchMax = 0x4000U;
constexpr std::uint32_t kGaussIndexShift = 4U;
constexpr std::uint32_t kGaussIndexMask = 0xFFU;
constexpr std::uint32_t kFractionBits = 15U;
constexpr std::int32_t kLevelMax = 0x7FFF;
constexpr std::int32_t kExpAttackKnee = 0x6000;
constexpr std::int32_t kSustainLevelUnit = 0x800;
constexpr std::int32_t kRatePivot = 11;
constexpr std::int32_t kMaxWaitShift = 40;
constexpr std::int64_t kExpSlowdown = 4;
constexpr std::int32_t kPmonBias = 0x8000;

constexpr std::uint8_t kFlagEnd = 0x01U;
constexpr std::uint8_t kFlagRepeat = 0x02U;
constexpr std::uint8_t kFlagLoopStart = 0x04U;
constexpr int kMaxAdpcmShift = 12;
constexpr int kReservedAdpcmShift = 9;
constexpr int kMaxAdpcmFilter = 4;
constexpr int kAdpcmPredictorShift = 6;
constexpr unsigned kAdpcmNibbleShift = 12U;
constexpr unsigned kNibbleBits = 4U;
constexpr std::uint8_t kNibbleMask = 0x0FU;

// Register halfword indices (byte offset >> 1).
constexpr std::size_t kRegMainVolL = 0x180U >> 1U;
constexpr std::size_t kRegMainVolR = 0x182U >> 1U;
constexpr std::size_t kRegRevVolL = 0x184U >> 1U;
constexpr std::size_t kRegRevVolR = 0x186U >> 1U;
constexpr std::size_t kRegKeyOnLo = 0x188U >> 1U;
constexpr std::size_t kRegKeyOnHi = 0x18AU >> 1U;
constexpr std::size_t kRegKeyOffLo = 0x18CU >> 1U;
constexpr std::size_t kRegKeyOffHi = 0x18EU >> 1U;
constexpr std::size_t kRegPmonLo = 0x190U >> 1U;
constexpr std::size_t kRegPmonHi = 0x192U >> 1U;
constexpr std::size_t kRegNonLo = 0x194U >> 1U;
constexpr std::size_t kRegNonHi = 0x196U >> 1U;
constexpr std::size_t kRegEonLo = 0x198U >> 1U;
constexpr std::size_t kRegEonHi = 0x19AU >> 1U;
constexpr std::size_t kRegEndxLo = 0x19CU >> 1U;
constexpr std::size_t kRegEndxHi = 0x19EU >> 1U;
constexpr std::size_t kRegRevBase = 0x1A2U >> 1U;
constexpr std::size_t kRegTransAddr = 0x1A6U >> 1U;
constexpr std::size_t kRegTransFifo = 0x1A8U >> 1U;
constexpr std::size_t kRegSpuCnt = 0x1AAU >> 1U;
constexpr std::size_t kRegSpuStat = 0x1AEU >> 1U;
constexpr std::size_t kRegCdVolL = 0x1B0U >> 1U;
constexpr std::size_t kRegCdVolR = 0x1B2U >> 1U;
constexpr std::size_t kRegMainVolCurL = 0x1B8U >> 1U;
constexpr std::size_t kRegMainVolCurR = 0x1BAU >> 1U;
constexpr std::size_t kRegRevBaseIdx = 0x1C0U >> 1U;

// Voice register offsets within a 16-byte voice slot (in halfwords).
constexpr std::size_t kVoiceVolL = 0U;
constexpr std::size_t kVoiceVolR = 1U;
constexpr std::size_t kVoicePitch = 2U;
constexpr std::size_t kVoiceAddr = 3U;
constexpr std::size_t kVoiceAdsr1 = 4U;
constexpr std::size_t kVoiceAdsr2 = 5U;
constexpr std::size_t kVoiceEnvX = 6U;
constexpr std::size_t kVoiceLoopAddr = 7U;

// SPUCNT / SPUSTAT bit masks.
constexpr std::uint16_t kCntCdEnable = 1U << 0U;
constexpr std::uint16_t kCntCdReverb = 1U << 2U;
constexpr std::uint16_t kCntRevMasterEnable = 1U << 7U;
constexpr std::uint16_t kCntMuteSpu = 1U << 14U;
constexpr std::uint16_t kCntSpuEnable = 1U << 15U;
constexpr std::uint16_t kStatModeMask = 0x003FU;
constexpr std::uint16_t kStatCaptureHalf = 1U << 11U;
constexpr std::uint16_t kBootMainVol = 0x3FFFU;
constexpr std::uint16_t kBootCdVol = 0x7FFFU;
constexpr std::uint16_t kVolSweepBit = 0x8000U;
constexpr std::uint16_t kVolExpBit = 0x4000U;
constexpr std::uint16_t kVolDecBit = 0x2000U;
constexpr std::uint16_t kVolNegBit = 0x1000U;
constexpr std::uint16_t kVolFixedMask = 0x7FFFU;

// Reverb register indices relative to 0x1C0.
constexpr std::size_t kRevDApf1 = 0U;
constexpr std::size_t kRevDApf2 = 1U;
constexpr std::size_t kRevVIir = 2U;
constexpr std::size_t kRevVComb1 = 3U;
constexpr std::size_t kRevVComb2 = 4U;
constexpr std::size_t kRevVComb3 = 5U;
constexpr std::size_t kRevVComb4 = 6U;
constexpr std::size_t kRevVWall = 7U;
constexpr std::size_t kRevVApf1 = 8U;
constexpr std::size_t kRevVApf2 = 9U;
constexpr std::size_t kRevMLSame = 10U;
constexpr std::size_t kRevMRSame = 11U;
constexpr std::size_t kRevMLComb1 = 12U;
constexpr std::size_t kRevMRComb1 = 13U;
constexpr std::size_t kRevMLComb2 = 14U;
constexpr std::size_t kRevMRComb2 = 15U;
constexpr std::size_t kRevDLSame = 16U;
constexpr std::size_t kRevDRSame = 17U;
constexpr std::size_t kRevMLDiff = 18U;
constexpr std::size_t kRevMRDiff = 19U;
constexpr std::size_t kRevMLComb3 = 20U;
constexpr std::size_t kRevMRComb3 = 21U;
constexpr std::size_t kRevMLComb4 = 22U;
constexpr std::size_t kRevMRComb4 = 23U;
constexpr std::size_t kRevDLDiff = 24U;
constexpr std::size_t kRevDRDiff = 25U;
constexpr std::size_t kRevMLApf1 = 26U;
constexpr std::size_t kRevMRApf1 = 27U;
constexpr std::size_t kRevMLApf2 = 28U;
constexpr std::size_t kRevMRApf2 = 29U;
constexpr std::size_t kRevVLIn = 30U;
constexpr std::size_t kRevVRIn = 31U;

constexpr std::uint32_t kCaptureStride = 0x400U;
constexpr std::uint16_t kCaptureMask = 0x3FFU;
constexpr std::uint16_t kCaptureHalfBit = 0x200U;
constexpr std::uint32_t kReverbInSize = 64U;
constexpr std::uint32_t kReverbInMask = kReverbInSize - 1U;
constexpr std::uint32_t kReverbHalfSize = 32U;
constexpr std::uint32_t kReverbHalfMask = kReverbHalfSize - 1U;
constexpr std::uint32_t kReverbOutSize = 32U;
constexpr std::uint32_t kReverbOutMask = kReverbOutSize - 1U;
constexpr std::uint32_t kReverbDownDelay = 19U;
constexpr std::uint32_t kReverbUpDelay = 10U;
constexpr int kReverbUpTaps = 20;
constexpr int kReverbHalfTaps = kReverbUpTaps / 2;
constexpr std::uint32_t kNoiseTimerBase = 0x20000U;
constexpr std::int32_t kMixGainUnityQ8 = 256;
constexpr unsigned kMixGainShiftQ8 = 8U;
constexpr std::uint16_t kNoiseStepBias = 4U;
constexpr unsigned kNoiseStepShift = 8U;
constexpr unsigned kNoiseFreqShift = 10U;
constexpr std::uint16_t kNoiseStepMask = 3U;
constexpr std::uint16_t kNoiseShiftMask = 15U;

constexpr std::array<int, 5> kAdpcmPos = {0, 60, 115, 98, 122};
constexpr std::array<int, 5> kAdpcmNeg = {0, 0, -52, -55, -60};
alignas(64) constexpr std::array<std::int16_t, kReverbUpTaps> kReverbFirTaps20 = {
    -2,    4,     -20,  70,    -206, 532,  -1232, 2664, -5920, 20492,
    20492, -5920, 2664, -1232, 532,  -206, 70,    -20,  4,     -2,
};

// Exact 512-entry psx-spx Gaussian interpolation table (verified against
// psx-audio/src/spu/gauss.rs).
constexpr std::array<std::int16_t, kGaussRawSize> kGaussRaw = {
    -1,    -1,    -1,    -1,    -1,    -1,    -1,    -1,    -1,    -1,    -1,    -1,    -1,
    -1,    -1,    -1,    0,     0,     0,     0,     0,     0,     0,     1,     1,     1,
    1,     2,     2,     2,     3,     3,     3,     4,     4,     5,     5,     6,     7,
    7,     8,     9,     9,     10,    11,    12,    13,    14,    15,    16,    17,    18,
    19,    21,    22,    24,    25,    27,    28,    30,    32,    33,    35,    37,    39,
    41,    44,    46,    48,    51,    53,    56,    58,    61,    64,    67,    70,    73,
    77,    80,    84,    87,    91,    95,    99,    103,   107,   111,   116,   120,   125,
    130,   135,   140,   145,   150,   156,   161,   167,   173,   179,   186,   192,   199,
    205,   212,   219,   227,   234,   242,   250,   257,   266,   274,   283,   291,   300,
    309,   319,   328,   338,   348,   358,   369,   379,   390,   401,   412,   424,   436,
    448,   460,   473,   485,   498,   512,   525,   539,   553,   567,   582,   597,   612,
    627,   643,   659,   675,   692,   708,   726,   743,   761,   779,   797,   816,   835,
    854,   874,   894,   914,   935,   956,   977,   999,   1020,  1043,  1066,  1089,  1112,
    1136,  1160,  1184,  1209,  1234,  1260,  1286,  1312,  1339,  1366,  1394,  1422,  1450,
    1479,  1508,  1537,  1567,  1598,  1628,  1660,  1691,  1723,  1756,  1789,  1822,  1856,
    1890,  1924,  1959,  1995,  2031,  2067,  2104,  2141,  2179,  2217,  2256,  2295,  2334,
    2374,  2415,  2456,  2497,  2539,  2582,  2624,  2668,  2712,  2756,  2801,  2846,  2892,
    2938,  2985,  3032,  3079,  3128,  3176,  3225,  3275,  3325,  3376,  3427,  3479,  3531,
    3584,  3637,  3691,  3745,  3799,  3855,  3910,  3967,  4023,  4081,  4138,  4197,  4255,
    4315,  4374,  4435,  4495,  4557,  4619,  4681,  4744,  4807,  4871,  4935,  5000,  5065,
    5131,  5197,  5264,  5332,  5399,  5468,  5536,  5606,  5676,  5746,  5817,  5888,  5959,
    6032,  6104,  6177,  6251,  6325,  6400,  6475,  6550,  6626,  6702,  6779,  6856,  6934,
    7012,  7091,  7170,  7249,  7329,  7409,  7490,  7571,  7653,  7735,  7817,  7900,  7983,
    8066,  8150,  8234,  8319,  8404,  8489,  8575,  8661,  8748,  8834,  8922,  9009,  9097,
    9185,  9273,  9362,  9451,  9541,  9630,  9720,  9811,  9901,  9992,  10083, 10174, 10266,
    10358, 10450, 10542, 10635, 10727, 10820, 10913, 11007, 11100, 11194, 11288, 11382, 11476,
    11571, 11665, 11760, 11855, 11950, 12045, 12140, 12236, 12331, 12427, 12522, 12618, 12714,
    12809, 12905, 13001, 13097, 13193, 13289, 13385, 13481, 13577, 13673, 13769, 13865, 13961,
    14056, 14152, 14248, 14343, 14439, 14534, 14630, 14725, 14820, 14915, 15010, 15104, 15199,
    15293, 15387, 15481, 15575, 15669, 15762, 15855, 15948, 16041, 16133, 16226, 16317, 16409,
    16500, 16592, 16682, 16773, 16863, 16953, 17042, 17131, 17220, 17308, 17396, 17484, 17571,
    17658, 17744, 17830, 17916, 18001, 18086, 18170, 18254, 18337, 18420, 18502, 18584, 18665,
    18746, 18826, 18905, 18985, 19063, 19141, 19219, 19295, 19372, 19447, 19522, 19597, 19671,
    19744, 19816, 19888, 19959, 20030, 20100, 20169, 20238, 20306, 20373, 20439, 20505, 20570,
    20634, 20698, 20760, 20822, 20884, 20944, 21004, 21063, 21121, 21178, 21235, 21290, 21345,
    21399, 21452, 21505, 21556, 21607, 21657, 21706, 21754, 21801, 21848, 21893, 21938, 21982,
    22025, 22066, 22107, 22148, 22187, 22225, 22262, 22299, 22334, 22369, 22402, 22435, 22467,
    22498, 22527, 22556, 22584, 22611, 22637, 22662, 22686, 22709, 22731, 22752, 22772, 22791,
    22809, 22826, 22842, 22857, 22872, 22885, 22897, 22908, 22918, 22927, 22935, 22942, 22948,
    22953, 22957, 22960, 22962, 22963,
};

consteval std::array<std::array<std::int16_t, kGaussTaps>, kGaussEntries> BuildGaussTable()
{
    std::array<std::array<std::int16_t, kGaussTaps>, kGaussEntries> table{};
    for (std::size_t frac = 0U; frac < kGaussEntries; ++frac)
    {
        table[frac][0] = kGaussRaw[kGaussHalfMask - frac];
        table[frac][1] = kGaussRaw[kGaussFullMask - frac];
        table[frac][2] = kGaussRaw[kGaussHalfOffset + frac];
        table[frac][kGaussLastTap] = kGaussRaw[frac];
    }
    return table;
}

alignas(64) constexpr auto kGauss = BuildGaussTable();

std::int16_t ReadRamLe16(const std::uint8_t* ram, std::uint32_t addr) noexcept
{
    if constexpr (std::endian::native == std::endian::little)
    {
        std::int16_t val = 0;
        std::memcpy(&val, &ram[addr], sizeof(val));
        return val;
    }
    else
    {
        return static_cast<std::int16_t>(core::ReadLe16(&ram[addr]));
    }
}

void WriteRamLe16(std::uint8_t* ram, std::uint32_t addr, std::int16_t value) noexcept
{
    if constexpr (std::endian::native == std::endian::little)
    {
        std::memcpy(&ram[addr], &value, sizeof(value));
    }
    else
    {
        core::WriteLe16(&ram[addr], static_cast<std::uint16_t>(value));
    }
}

std::int16_t FixedVolume(std::uint16_t reg)
{
    return static_cast<std::int16_t>(static_cast<std::uint16_t>(reg & kVolFixedMask) << 1U);
}

std::int32_t Mul15(std::int32_t sample, std::uint16_t reg)
{
    return (sample * static_cast<std::int32_t>(static_cast<std::int16_t>(reg))) >> kFractionBits;
}

struct RateParams
{
    bool exponential = false;
    bool decrease = false;
    std::int32_t shift = 0;
    std::int32_t step = 0;
};

RateParams DecodeAdsrRate(AdsrPhase phase, std::uint16_t adsr1, std::uint16_t adsr2)
{
    constexpr int kShiftMask5 = 0x1F;
    constexpr int kShiftMask4 = 0x0F;
    constexpr int kStepMask2 = 3;
    constexpr int kIncBase = 7;
    constexpr int kDecBase = -8;
    constexpr int kAttackShiftPos = 10;
    constexpr int kAttackStepPos = 8;
    constexpr int kDecayShiftPos = 4;
    constexpr int kSustainStepPos = 6;
    constexpr int kSustainShiftPos = 8;
    constexpr int kReleaseExpBit = 0x20;
    const int a1 = static_cast<int>(adsr1);
    const int a2 = static_cast<int>(adsr2);
    switch (phase)
    {
    case AdsrPhase::Attack:
        return {.exponential = (adsr1 & kVolSweepBit) != 0U,
                .decrease = false,
                .shift = (a1 >> kAttackShiftPos) & kShiftMask5,
                .step = kIncBase - ((a1 >> kAttackStepPos) & kStepMask2)};
    case AdsrPhase::Decay:
        return {.exponential = true,
                .decrease = true,
                .shift = (a1 >> kDecayShiftPos) & kShiftMask4,
                .step = kDecBase};
    case AdsrPhase::Sustain:
    {
        const bool dec = (adsr2 & kVolExpBit) != 0U;
        const int bits = (a2 >> kSustainStepPos) & kStepMask2;
        return {.exponential = (adsr2 & kVolSweepBit) != 0U,
                .decrease = dec,
                .shift = (a2 >> kSustainShiftPos) & kShiftMask5,
                .step = dec ? (kDecBase + bits) : (kIncBase - bits)};
    }
    case AdsrPhase::Release:
    case AdsrPhase::Off:
        return {.exponential = (a2 & kReleaseExpBit) != 0,
                .decrease = true,
                .shift = a2 & kShiftMask5,
                .step = kDecBase};
    }
    return {};
}

std::pair<std::int64_t, std::int32_t> ComputeEnvelopeStep(const RateParams& rate,
                                                          std::int32_t level)
{
    const int wait_shift = std::clamp(rate.shift - kRatePivot, 0, kMaxWaitShift);
    std::int64_t cycles = std::int64_t{1} << wait_shift;
    const int step_shift = std::max(kRatePivot - rate.shift, 0);
    std::int32_t step = rate.step * (1 << step_shift);
    if (rate.exponential && !rate.decrease && level > kExpAttackKnee)
    {
        cycles *= kExpSlowdown;
    }
    if (rate.exponential && rate.decrease)
    {
        step = (step * level) >> kFractionBits;
        if (level > 0 && step == 0)
        {
            step = rate.step < 0 ? -1 : 1;
        }
    }
    return {cycles, step};
}

inline std::int16_t InterpolateGaussPtr(const std::int16_t* h, std::uint32_t counter) noexcept
{
    const auto frac = static_cast<std::size_t>((counter >> kGaussIndexShift) & kGaussIndexMask);
    const auto& g = kGauss[frac];
    std::int32_t acc = (static_cast<std::int32_t>(g[0]) * h[0]) >> kFractionBits;
    acc += (static_cast<std::int32_t>(g[1]) * h[1]) >> kFractionBits;
    acc += (static_cast<std::int32_t>(g[2]) * h[2]) >> kFractionBits;
    acc += (static_cast<std::int32_t>(g[kGaussLastTap]) * h[kGaussLastTap]) >> kFractionBits;
    return core::Clamp16(acc);
}

void DecodeAdpcmBlockImpl(const std::uint8_t* block, std::int16_t& prev1, std::int16_t& prev2,
                          std::int16_t* out) noexcept
{
    int shift = block[0] & kNibbleMask;
    if (shift > kMaxAdpcmShift)
    {
        shift = kReservedAdpcmShift;
    }
    int filter = (block[0] >> kNibbleBits) & kNibbleMask;
    if (filter > kMaxAdpcmFilter)
    {
        filter = 0;
    }
    const int f0 = kAdpcmPos[static_cast<std::size_t>(filter)];
    const int f1 = kAdpcmNeg[static_cast<std::size_t>(filter)];
    int p1 = prev1;
    int p2 = prev2;

    for (std::size_t i = 0U; i < kAdpcmDataBytes; ++i)
    {
        const std::uint8_t byte = block[2U + i];
        const auto lo = static_cast<std::uint16_t>(byte & kNibbleMask);
        const int scaled0 =
            static_cast<int>(static_cast<std::int16_t>(lo << kAdpcmNibbleShift)) >> shift;
        const int pred0 = ((p1 * f0) >> kAdpcmPredictorShift) + ((p2 * f1) >> kAdpcmPredictorShift);
        const std::int16_t s0 = core::Clamp16(scaled0 + pred0);
        out[i * 2U] = s0;
        p2 = p1;
        p1 = s0;

        const auto hi = static_cast<std::uint16_t>(byte >> kNibbleBits);
        const int scaled1 =
            static_cast<int>(static_cast<std::int16_t>(hi << kAdpcmNibbleShift)) >> shift;
        const int pred1 = ((p1 * f0) >> kAdpcmPredictorShift) + ((p2 * f1) >> kAdpcmPredictorShift);
        const std::int16_t s1 = core::Clamp16(scaled1 + pred1);
        out[(i * 2U) + 1U] = s1;
        p2 = p1;
        p1 = s1;
    }
    prev1 = static_cast<std::int16_t>(p1);
    prev2 = static_cast<std::int16_t>(p2);
}

struct SpuReverbSnapshot
{
    std::uint32_t cursor = 0U;
    std::array<std::array<std::int32_t, 2>, kReverbInSize> input_ring{};
    std::array<std::array<std::int16_t, kReverbOutSize>, 2> output_ring{};
    std::array<std::uint32_t, 2> output_ticks{};
};

struct SpuSnapshotPod
{
    std::array<SpuVoice, kSpuNumVoices> voices{};
    VolumeSweep main_vol_l{};
    VolumeSweep main_vol_r{};
    std::uint32_t active_mask = 0U;
    std::uint32_t transfer_addr = 0U;
    std::uint32_t ticks = 0U;
    std::int32_t noise_timer = 0;
    SpuReverbSnapshot reverb{};
    std::uint16_t capture_pos = 0U;
    std::int16_t noise_level = 1;
    std::array<std::uint16_t, kSpuRegHalfwords> regs{};
    std::array<std::uint8_t, kSpuRamSize> ram{};
};

SpuWriteObserver s_write_observer = nullptr;
void* s_write_observer_user = nullptr;

}

void Spu::Init()
{
    if (m_initialized)
    {
        return;
    }
    Reset(false);
    SetRegRaw(kRegSpuCnt, kCntSpuEnable | kCntMuteSpu | kCntCdEnable);
    SetRegRaw(kRegMainVolL, kBootMainVol);
    SetRegRaw(kRegMainVolR, kBootMainVol);
    SetRegRaw(kRegCdVolL, kBootCdVol);
    SetRegRaw(kRegCdVolR, kBootCdVol);
    m_main_vol_l.current = FixedVolume(kBootMainVol);
    m_main_vol_r.current = FixedVolume(kBootMainVol);
    SetRegRaw(kRegMainVolCurL, static_cast<std::uint16_t>(m_main_vol_l.current));
    SetRegRaw(kRegMainVolCurR, static_cast<std::uint16_t>(m_main_vol_r.current));
    m_initialized = true;
}

void Spu::Reset(bool hot)
{
    if (!hot)
    {
        m_ram.fill(0U);
    }
    m_voices = {};
    m_voice_window = {};
    m_regs.fill(0U);
    m_active_mask = 0U;
    m_transfer_addr = 0U;
    m_ticks = 0U;
    m_capture_pos = 0U;
    m_noise_level = 1;
    m_noise_timer = 0;
    m_main_vol_l = {};
    m_main_vol_r = {};
    m_reverb = {};
    m_music_voice_mask = 0U;
    m_next_keyon_music_mask = 0U;
    m_initialized = true;
    SyncExternalRegs();
}

void Spu::BindExternalRegs(std::uint16_t* regs)
{
    m_external_regs = regs;
    SyncExternalRegs();
}

void Spu::SetRegRaw(std::size_t index, std::uint16_t value)
{
    m_regs[index] = value;
    if (m_external_regs != nullptr)
    {
        m_external_regs[index] = value;
    }
}

void Spu::SyncExternalRegs() const
{
    if (m_external_regs != nullptr)
    {
        std::memcpy(m_external_regs, m_regs.data(), kSpuRegBytes);
    }
}

void Spu::SetTransferAddr(std::uint32_t addr)
{
    m_transfer_addr = addr & kRamMask;
}

void Spu::FifoWrite(std::uint16_t word)
{
    constexpr std::uint16_t kByteMask = 0xFFU;
    constexpr unsigned kByteShift = 8U;
    m_ram[m_transfer_addr] = static_cast<std::uint8_t>(word & kByteMask);
    m_ram[(m_transfer_addr + 1U) & kRamMask] =
        static_cast<std::uint8_t>((word >> kByteShift) & kByteMask);
    m_transfer_addr = (m_transfer_addr + 2U) & kRamMask;
}

void Spu::FifoWriteBulk(const std::uint8_t* src, std::uint32_t size)
{
    MemWrite(m_transfer_addr, src, size);
    m_transfer_addr = (m_transfer_addr + size) & kRamMask;
}

void Spu::MemRead(std::uint32_t offset, void* dst, std::uint32_t size) const
{
    const std::uint32_t start = offset & kRamMask;
    const std::uint32_t head = static_cast<std::uint32_t>(kSpuRamSize) - start;
    if (size <= head)
    {
        std::memcpy(dst, &m_ram[start], size);
        return;
    }
    std::memcpy(dst, &m_ram[start], head);
    std::memcpy(static_cast<std::uint8_t*>(dst) + head, m_ram.data(), size - head);
}

void Spu::MemWrite(std::uint32_t offset, const void* src, std::uint32_t size)
{
    const std::uint32_t start = offset & kRamMask;
    const std::uint32_t head = static_cast<std::uint32_t>(kSpuRamSize) - start;
    if (size <= head)
    {
        std::memcpy(&m_ram[start], src, size);
        return;
    }
    std::memcpy(&m_ram[start], src, head);
    std::memcpy(m_ram.data(), static_cast<const std::uint8_t*>(src) + head, size - head);
}

void Spu::KeyOnVoice(std::size_t voice)
{
    const std::size_t base = voice * kVoiceRegStride;
    SpuVoice& v = m_voices[voice];
    v.cur_addr = (static_cast<std::uint32_t>(m_regs[base + kVoiceAddr]) << kAddrShift) & kRamMask;
    v.repeat_addr =
        (static_cast<std::uint32_t>(m_regs[base + kVoiceLoopAddr]) << kAddrShift) & kRamMask;
    v.loop_addr_written = false;
    v.adpcm_prev1 = 0;
    v.adpcm_prev2 = 0;
    v.history = {};
    m_voice_window[voice][0] = 0;
    m_voice_window[voice][1] = 0;
    m_voice_window[voice][2] = 0;
    v.counter = 0U;
    v.pushed = 0U;
    v.ended = false;
    v.key_off_pending = false;

    v.env_level = 0;
    v.env_phase = AdsrPhase::Attack;
    const RateParams rate =
        DecodeAdsrRate(AdsrPhase::Attack, m_regs[base + kVoiceAdsr1], m_regs[base + kVoiceAdsr2]);
    v.env_wait = ComputeEnvelopeStep(rate, 0).first;
    SetRegRaw(base + kVoiceEnvX, 0U);

    const std::size_t endx_idx = (voice < 16U) ? kRegEndxLo : kRegEndxHi;
    const auto endx_bit = static_cast<std::uint16_t>(1U << ((voice < 16U) ? voice : (voice - 16U)));
    SetRegRaw(endx_idx, static_cast<std::uint16_t>(m_regs[endx_idx] & ~endx_bit));

    const std::uint32_t bit = 1U << voice;
    if ((m_next_keyon_music_mask & bit) != 0U)
    {
        m_music_voice_mask |= bit;
        m_next_keyon_music_mask &= ~bit;
    }
    else
    {
        m_music_voice_mask &= ~bit;
    }

    m_active_mask |= bit;
    DecodeBlock(voice);
}

void Spu::KeyOffVoice(std::size_t voice)
{
    SpuVoice& v = m_voices[voice];
    if (v.env_phase != AdsrPhase::Off && v.env_phase != AdsrPhase::Release)
    {
        v.env_phase = AdsrPhase::Release;
        const std::size_t base = voice * kVoiceRegStride;
        const RateParams rate = DecodeAdsrRate(AdsrPhase::Release, m_regs[base + kVoiceAdsr1],
                                               m_regs[base + kVoiceAdsr2]);
        v.env_wait = ComputeEnvelopeStep(rate, v.env_level).first;
    }
}

void Spu::WriteVoiceReg(std::size_t voice, std::size_t field, std::size_t idx, std::uint16_t value)
{
    SpuVoice& v = m_voices[voice];
    if (field == kVoiceVolL && (value & kVolSweepBit) == 0U)
    {
        v.vol_l.current = FixedVolume(value);
    }
    else if (field == kVoiceVolR && (value & kVolSweepBit) == 0U)
    {
        v.vol_r.current = FixedVolume(value);
    }
    else if (field == kVoiceEnvX)
    {
        v.env_level = std::clamp<std::int32_t>(static_cast<std::int16_t>(value), 0, kLevelMax);
        SetRegRaw(idx, static_cast<std::uint16_t>(v.env_level));
    }
    else if (field == kVoiceLoopAddr)
    {
        v.repeat_addr = (static_cast<std::uint32_t>(value) << kAddrShift) & kRamMask;
        v.loop_addr_written = true;
    }
}

void Spu::ApplyVoiceMask(std::size_t base_v, std::size_t count, std::uint16_t value, bool key_on)
{
    for (std::size_t i = 0U; i < count; ++i)
    {
        if ((value & (1U << i)) != 0U)
        {
            if (key_on)
            {
                KeyOnVoice(base_v + i);
            }
            else
            {
                KeyOffVoice(base_v + i);
            }
        }
    }
}

void Spu::WriteControlReg(std::size_t idx, std::uint16_t value)
{
    switch (idx)
    {
    case kRegMainVolL:
        if ((value & kVolSweepBit) == 0U)
        {
            m_main_vol_l.current = FixedVolume(value);
            SetRegRaw(kRegMainVolCurL, static_cast<std::uint16_t>(m_main_vol_l.current));
        }
        break;
    case kRegMainVolR:
        if ((value & kVolSweepBit) == 0U)
        {
            m_main_vol_r.current = FixedVolume(value);
            SetRegRaw(kRegMainVolCurR, static_cast<std::uint16_t>(m_main_vol_r.current));
        }
        break;
    case kRegKeyOnLo:
        ApplyVoiceMask(0U, kLoVoiceCount, value, true);
        break;
    case kRegKeyOnHi:
        ApplyVoiceMask(kLoVoiceCount, kHiVoiceCount, value, true);
        break;
    case kRegKeyOffLo:
        ApplyVoiceMask(0U, kLoVoiceCount, value, false);
        break;
    case kRegKeyOffHi:
        ApplyVoiceMask(kLoVoiceCount, kHiVoiceCount, value, false);
        break;
    case kRegTransAddr:
        SetTransferAddr(static_cast<std::uint32_t>(value) << kAddrShift);
        break;
    case kRegRevBase:
        m_reverb.cursor = ReverbBase();
        break;
    case kRegTransFifo:
        FifoWrite(value);
        break;
    default:
        break;
    }
}

void Spu::WriteReg(std::uint32_t reg_offset, std::uint16_t value)
{
    if (reg_offset >= kSpuRegBytes || (reg_offset & 1U) != 0U)
    {
        return;
    }
    const std::size_t idx = reg_offset >> 1U;
    if (idx == kRegSpuStat || idx == kRegEndxLo || idx == kRegEndxHi)
    {
        return;
    }
    SetRegRaw(idx, value);
    if (reg_offset < kVoiceTableEnd)
    {
        WriteVoiceReg(reg_offset / kVoiceRegBytes, idx % kVoiceRegStride, idx, value);
        return;
    }
    WriteControlReg(idx, value);
}

std::uint16_t Spu::ReadReg(std::uint32_t reg_offset) const
{
    if ((reg_offset & 1U) != 0U)
    {
        return 0U;
    }
    constexpr std::uint32_t kVoiceCurVolBase = 0x200U;
    constexpr std::uint32_t kVoiceCurVolEnd = kVoiceCurVolBase + (kSpuNumVoices * 4U);
    if (reg_offset >= kVoiceCurVolBase && reg_offset < kVoiceCurVolEnd)
    {
        const std::size_t voice = (reg_offset - kVoiceCurVolBase) >> 2U;
        const std::int16_t cur =
            (reg_offset & 2U) == 0U ? m_voices[voice].vol_l.current : m_voices[voice].vol_r.current;
        return static_cast<std::uint16_t>(cur);
    }
    if (reg_offset >= kSpuRegBytes)
    {
        return 0U;
    }
    const std::size_t idx = reg_offset >> 1U;
    if (idx == kRegTransAddr)
    {
        return static_cast<std::uint16_t>((m_transfer_addr >> kAddrShift) & kU16Mask);
    }
    if (idx == kRegSpuStat)
    {
        return static_cast<std::uint16_t>((m_regs[kRegSpuCnt] & kStatModeMask) |
                                          (m_regs[kRegSpuStat] & kStatCaptureHalf));
    }
    return m_regs[idx];
}

void Spu::DecodeBlock(std::size_t voice)
{
    SpuVoice& v = m_voices[voice];
    std::array<std::uint8_t, kAdpcmBlockBytes> wrap_raw{};
    const std::uint8_t* raw = nullptr;
    if (v.cur_addr <= kSpuRamSize - kAdpcmBlockBytes) [[likely]]
    {
        raw = &m_ram[v.cur_addr];
    }
    else
    {
        for (std::size_t i = 0U; i < kAdpcmBlockBytes; ++i)
        {
            wrap_raw[i] = m_ram[(v.cur_addr + i) & kRamMask];
        }
        raw = wrap_raw.data();
    }
    v.block_flags = raw[1];
    if ((v.block_flags & kFlagLoopStart) != 0U && !v.loop_addr_written)
    {
        v.repeat_addr = v.cur_addr;
    }
    DecodeAdpcmBlockImpl(raw, v.adpcm_prev1, v.adpcm_prev2,
                         m_voice_window[voice].data() + kVoiceWindowPrefix);
    v.pushed = 0U;
}

void Spu::NextBlock(std::size_t voice)
{
    SpuVoice& v = m_voices[voice];
    if ((v.block_flags & kFlagEnd) != 0U)
    {
        const std::size_t endx_idx = (voice < 16U) ? kRegEndxLo : kRegEndxHi;
        const auto endx_bit =
            static_cast<std::uint16_t>(1U << ((voice < 16U) ? voice : (voice - 16U)));
        SetRegRaw(endx_idx, static_cast<std::uint16_t>(m_regs[endx_idx] | endx_bit));

        if ((v.block_flags & kFlagRepeat) != 0U)
        {
            v.cur_addr = v.repeat_addr;
        }
        else
        {
            v.env_level = 0;
            v.env_phase = AdsrPhase::Off;
            v.ended = true;
            m_active_mask &= ~(1U << voice);
            SetRegRaw((voice * kVoiceRegStride) + kVoiceEnvX, 0U);
            return;
        }
    }
    else
    {
        v.cur_addr = (v.cur_addr + static_cast<std::uint32_t>(kAdpcmBlockBytes)) & kRamMask;
    }
    auto& w = m_voice_window[voice];
    w[0] = w[kAdpcmBlockSamples];
    w[1] = w[kAdpcmBlockSamples + 1U];
    w[2] = w[kAdpcmBlockSamples + 2U];
    DecodeBlock(voice);
}

void Spu::RebuildVoiceWindow(std::size_t voice) noexcept
{
    const SpuVoice& v = m_voices[voice];
    auto& w = m_voice_window[voice];
    w.fill(0);
    std::memcpy(w.data() + kVoiceWindowPrefix, v.samples.data(),
                kAdpcmBlockSamples * sizeof(std::int16_t));
    if (v.pushed == 0U)
    {
        w[0] = v.history[1];
        w[1] = v.history[2];
        w[2] = v.history[kGaussLastTap];
    }
    else if (v.pushed == 1U)
    {
        w[0] = v.history[0];
        w[1] = v.history[1];
        w[2] = v.history[2];
    }
    else if (v.pushed == 2U)
    {
        w[1] = v.history[0];
        w[2] = v.history[1];
    }
    else if (v.pushed == kVoiceWindowPrefix)
    {
        w[2] = v.history[0];
    }
}

void Spu::StepEnvelopeSlow(std::size_t voice)
{
    SpuVoice& v = m_voices[voice];
    const std::size_t base = voice * kVoiceRegStride;
    const std::uint16_t adsr1 = m_regs[base + kVoiceAdsr1];
    const std::uint16_t adsr2 = m_regs[base + kVoiceAdsr2];
    const AdsrPhase old_phase = v.env_phase;
    const std::int32_t old_level = v.env_level;
    const RateParams rate = DecodeAdsrRate(old_phase, adsr1, adsr2);
    const auto [_, step] = ComputeEnvelopeStep(rate, old_level);
    v.env_level = std::clamp<std::int32_t>(old_level + step, 0, kLevelMax);

    if (old_phase == AdsrPhase::Attack && v.env_level >= kLevelMax)
    {
        v.env_phase = AdsrPhase::Decay;
    }
    else if (old_phase == AdsrPhase::Decay)
    {
        const std::int32_t sustain_lvl =
            std::min<std::int32_t>(((adsr1 & kNibbleMask) + 1) * kSustainLevelUnit, kLevelMax);
        if (v.env_level <= sustain_lvl)
        {
            v.env_phase = AdsrPhase::Sustain;
        }
    }
    else if (old_phase == AdsrPhase::Release && v.env_level == 0)
    {
        v.env_phase = AdsrPhase::Off;
        m_active_mask &= ~(1U << voice);
    }

    if (v.env_phase != AdsrPhase::Off)
    {
        const RateParams next_rate =
            (v.env_phase == old_phase) ? rate : DecodeAdsrRate(v.env_phase, adsr1, adsr2);
        v.env_wait = ComputeEnvelopeStep(next_rate, v.env_level).first;
    }
    if (v.env_level != old_level)
    {
        SetRegRaw(base + kVoiceEnvX, static_cast<std::uint16_t>(v.env_level));
    }
}

void StepVolumeSweepSlow(VolumeSweep& sweep, std::uint16_t reg)
{
    constexpr int kShiftMask5 = 0x1F;
    constexpr int kStepMask2 = 3;
    constexpr int kIncBase = 7;
    constexpr int kDecBase = -8;
    const bool exp = (reg & kVolExpBit) != 0U;
    const bool dec = (reg & kVolDecBit) != 0U;
    const bool neg = (reg & kVolNegBit) != 0U;
    const int shift = (static_cast<int>(reg) >> 2) & kShiftMask5;
    const int bits = static_cast<int>(reg) & kStepMask2;
    const bool dec_step = dec != neg;
    const RateParams rate{
        .exponential = exp,
        .decrease = dec,
        .shift = shift,
        .step = dec_step ? (kDecBase + bits) : (kIncBase - bits),
    };
    const std::int32_t mag = std::abs(static_cast<std::int32_t>(sweep.current));
    const auto [cycles, signed_step] = ComputeEnvelopeStep(rate, mag);
    const std::int32_t lo = neg ? std::numeric_limits<std::int16_t>::min() : 0;
    const std::int32_t hi = neg ? 0 : kLevelMax;
    sweep.current =
        static_cast<std::int16_t>(std::clamp<std::int32_t>(sweep.current + signed_step, lo, hi));
    sweep.wait = cycles;
}

std::int32_t StepSweepAndCurrent(VolumeSweep& sweep, std::uint16_t reg, bool fixed,
                                 std::int16_t fixed_val)
{
    if (fixed)
    {
        sweep.current = fixed_val;
        return fixed_val;
    }
    if (--sweep.wait <= 0)
    {
        StepVolumeSweepSlow(sweep, reg);
    }
    return sweep.current;
}

std::int32_t RegBytes(std::uint16_t reg_val) noexcept
{
    return static_cast<std::int32_t>(reg_val) << kAddrShift;
}

constexpr std::size_t kReverbCombCount = 4U;
constexpr std::size_t kReverbComb3Idx = 3U;

struct Spu::ReverbBlockParams
{
    std::uint32_t base = 0U;
    std::int32_t span = 0;
    bool write_enabled = false;
    std::uint16_t v_wall = 0U;
    std::uint16_t v_iir = 0U;
    std::uint16_t v_comb1 = 0U;
    std::uint16_t v_comb2 = 0U;
    std::uint16_t v_comb3 = 0U;
    std::uint16_t v_comb4 = 0U;
    std::uint16_t v_apf1 = 0U;
    std::uint16_t v_apf2 = 0U;
    std::array<std::uint16_t, 2> v_in{};
    std::array<std::int32_t, 2> m_same{};
    std::array<std::int32_t, 2> m_same_prev{};
    std::array<std::int32_t, 2> d_same{};
    std::array<std::int32_t, 2> m_diff{};
    std::array<std::int32_t, 2> m_diff_prev{};
    std::array<std::int32_t, 2> d_diff_other{};
    std::array<std::array<std::int32_t, kReverbCombCount>, 2> m_comb{};
    std::array<std::int32_t, 2> m_apf1{};
    std::array<std::int32_t, 2> d_apf1{};
    std::array<std::int32_t, 2> m_apf2{};
    std::array<std::int32_t, 2> d_apf2{};
};

void Spu::AdvanceNoiseSilent(int block)
{
    const std::uint16_t cnt = m_regs[kRegSpuCnt];
    const auto step =
        static_cast<std::int32_t>(kNoiseStepBias + ((cnt >> kNoiseStepShift) & kNoiseStepMask));
    const std::int32_t total = step * block;
    if (m_noise_timer >= total) [[likely]]
    {
        m_noise_timer -= total;
        return;
    }
    for (int i = 0; i < block; ++i)
    {
        (void)StepNoise();
    }
}

std::int16_t Spu::StepNoise()
{
    const std::uint16_t cnt = m_regs[kRegSpuCnt];
    const auto step =
        static_cast<std::int32_t>(kNoiseStepBias + ((cnt >> kNoiseStepShift) & kNoiseStepMask));
    const unsigned shift = (cnt >> kNoiseFreqShift) & kNoiseShiftMask;
    m_noise_timer -= step;
    if (m_noise_timer < 0)
    {
        const auto u = static_cast<std::uint16_t>(m_noise_level);
        constexpr unsigned kTapA = 15U;
        constexpr unsigned kTapB = 12U;
        constexpr unsigned kTapC = 11U;
        constexpr unsigned kTapD = 10U;
        const auto parity = static_cast<std::uint16_t>(
            ((u >> kTapA) ^ (u >> kTapB) ^ (u >> kTapC) ^ (u >> kTapD) ^ 1U) & 1U);
        m_noise_level = static_cast<std::int16_t>((u << 1U) | parity);
        const auto period = static_cast<std::int32_t>(kNoiseTimerBase >> shift);
        m_noise_timer += period;
        if (m_noise_timer < 0)
        {
            m_noise_timer += period;
        }
    }
    return m_noise_level;
}

std::uint32_t Spu::ReverbBase() const
{
    constexpr auto kLastPair = static_cast<std::uint32_t>(kSpuRamSize - 2U);
    const std::uint32_t raw =
        (static_cast<std::uint32_t>(m_regs[kRegRevBase]) << kAddrShift) & kRamMask;
    return std::min(raw, kLastPair) & ~1U;
}

namespace
{
std::int32_t NormReverbOffset(std::int32_t off, std::int32_t span) noexcept
{
    off %= span;
    return off < 0 ? (off + span) : off;
}
}

static_assert(kRevMRSame == kRevMLSame + 1U);
static_assert(kRevDRSame == kRevDLSame + 1U);
static_assert(kRevMRDiff == kRevMLDiff + 1U);
static_assert(kRevDRDiff == kRevDLDiff + 1U);
static_assert(kRevMRApf1 == kRevMLApf1 + 1U);
static_assert(kRevMRApf2 == kRevMLApf2 + 1U);
static_assert(kRevVRIn == kRevVLIn + 1U);
static_assert(kRevMRComb1 == kRevMLComb1 + 1U);
static_assert(kRevMRComb2 == kRevMLComb2 + 1U);
static_assert(kRevMRComb3 == kRevMLComb3 + 1U);
static_assert(kRevMRComb4 == kRevMLComb4 + 1U);

Spu::ReverbBlockParams Spu::BuildReverbBlockParams() const noexcept
{
    const std::uint16_t* const r = &m_regs[kRegRevBaseIdx];
    const std::uint32_t base = ReverbBase();
    const auto span = static_cast<std::int32_t>(kSpuRamSize - base);
    ReverbBlockParams rp{
        .base = base,
        .span = span,
        .write_enabled = (m_regs[kRegSpuCnt] & kCntRevMasterEnable) != 0U,
        .v_wall = r[kRevVWall],
        .v_iir = r[kRevVIir],
        .v_comb1 = r[kRevVComb1],
        .v_comb2 = r[kRevVComb2],
        .v_comb3 = r[kRevVComb3],
        .v_comb4 = r[kRevVComb4],
        .v_apf1 = r[kRevVApf1],
        .v_apf2 = r[kRevVApf2],
    };
    const auto d_apf1 = static_cast<std::int32_t>(r[kRevDApf1]);
    const auto d_apf2 = static_cast<std::int32_t>(r[kRevDApf2]);
    for (std::size_t c = 0U; c < 2U; ++c)
    {
        const std::int32_t ms = RegBytes(r[kRevMLSame + c]);
        const std::int32_t md = RegBytes(r[kRevMLDiff + c]);
        rp.v_in[c] = r[kRevVLIn + c];
        rp.m_same[c] = NormReverbOffset(ms, span);
        rp.m_same_prev[c] = NormReverbOffset(ms - 2, span);
        rp.d_same[c] = NormReverbOffset(RegBytes(r[kRevDLSame + c]), span);
        rp.m_diff[c] = NormReverbOffset(md, span);
        rp.m_diff_prev[c] = NormReverbOffset(md - 2, span);
        rp.d_diff_other[c] = NormReverbOffset(RegBytes(r[kRevDLDiff + (c ^ 1U)]), span);
        rp.m_comb[c][0] = NormReverbOffset(RegBytes(r[kRevMLComb1 + c]), span);
        rp.m_comb[c][1] = NormReverbOffset(RegBytes(r[kRevMLComb2 + c]), span);
        rp.m_comb[c][2] = NormReverbOffset(RegBytes(r[kRevMLComb3 + c]), span);
        rp.m_comb[c][kReverbComb3Idx] = NormReverbOffset(RegBytes(r[kRevMLComb4 + c]), span);
        rp.m_apf1[c] = NormReverbOffset(RegBytes(r[kRevMLApf1 + c]), span);
        rp.d_apf1[c] = NormReverbOffset(
            (static_cast<std::int32_t>(r[kRevMLApf1 + c]) - d_apf1) << kAddrShift, span);
        rp.m_apf2[c] = NormReverbOffset(RegBytes(r[kRevMLApf2 + c]), span);
        rp.d_apf2[c] = NormReverbOffset(
            (static_cast<std::int32_t>(r[kRevMLApf2 + c]) - d_apf2) << kAddrShift, span);
    }
    return rp;
}

std::int16_t Spu::ReverbNetwork(int ch, std::int32_t input, const ReverbBlockParams& rp)
{
    const auto c = static_cast<std::size_t>(ch);
    std::uint8_t* const ram = m_ram.data();
    const std::uint32_t base = rp.base;
    const std::int32_t rel =
        static_cast<std::int32_t>(m_reverb.cursor) - static_cast<std::int32_t>(base);
    const std::int32_t span = rp.span;
    const bool we = rp.write_enabled;

    const auto wrap = [base, rel, span](std::int32_t off) noexcept -> std::uint32_t
    {
        const std::int32_t w = rel + off;
        return base + static_cast<std::uint32_t>(w >= span ? (w - span) : w);
    };
    const auto rd = [ram, wrap](std::int32_t off) noexcept -> std::int32_t
    { return ReadRamLe16(ram, wrap(off)); };
    const auto wr = [ram, wrap, we](std::int32_t off, std::int32_t val) noexcept
    {
        if (we)
        {
            WriteRamLe16(ram, wrap(off), core::Clamp16(val));
        }
    };

    const std::int32_t v_in = Mul15(input, rp.v_in[c]);
    {
        const std::int32_t prev = rd(rp.m_same_prev[c]);
        const std::int32_t src = rd(rp.d_same[c]);
        wr(rp.m_same[c], Mul15(v_in + Mul15(src, rp.v_wall) - prev, rp.v_iir) + prev);
    }
    {
        const std::int32_t prev = rd(rp.m_diff_prev[c]);
        const std::int32_t src = rd(rp.d_diff_other[c]);
        wr(rp.m_diff[c], Mul15(v_in + Mul15(src, rp.v_wall) - prev, rp.v_iir) + prev);
    }
    std::int32_t comb = Mul15(rd(rp.m_comb[c][0]), rp.v_comb1);
    comb += Mul15(rd(rp.m_comb[c][1]), rp.v_comb2);
    comb += Mul15(rd(rp.m_comb[c][2]), rp.v_comb3);
    comb += Mul15(rd(rp.m_comb[c][kReverbComb3Idx]), rp.v_comb4);

    const std::int32_t delayed1 = rd(rp.d_apf1[c]);
    const std::int32_t next1 = comb - Mul15(delayed1, rp.v_apf1);
    wr(rp.m_apf1[c], next1);
    const std::int32_t apf1 = Mul15(next1, rp.v_apf1) + delayed1;

    const std::int32_t delayed2 = rd(rp.d_apf2[c]);
    const std::int32_t next2 = apf1 - Mul15(delayed2, rp.v_apf2);
    wr(rp.m_apf2[c], next2);
    const std::int32_t apf2 = Mul15(next2, rp.v_apf2) + delayed2;
    return core::Clamp16(apf2);
}

std::int32_t Spu::ReverbDownsample(int ch, std::uint32_t centre) const
{
    const auto c_idx = static_cast<std::size_t>(ch);
    const std::uint32_t first_slot = (centre - kReverbDownDelay) & kReverbInMask;
    const std::uint32_t tap_parity = first_slot & 1U;
    const std::uint32_t start = first_slot >> 1U;
    const std::uint32_t center_slot = (centre & kReverbInMask) >> 1U;
    const std::int16_t* samples = &m_reverb.input_half[c_idx][tap_parity][start];
    const std::int16_t* taps = kReverbFirTaps20.data();
    std::int32_t fir_acc = 0;
    for (int i = 0; i < kReverbHalfTaps; ++i)
    {
        fir_acc += static_cast<std::int32_t>(taps[i]) *
                   (static_cast<std::int32_t>(samples[i]) +
                    static_cast<std::int32_t>(samples[kReverbUpTaps - 1 - i]));
    }
    const std::int64_t acc =
        (static_cast<std::int64_t>(m_reverb.input_half[c_idx][tap_parity ^ 1U][center_slot])
         << kFractionBits) +
        static_cast<std::int64_t>(fir_acc);
    return core::Clamp16(static_cast<std::int32_t>(acc >> (kFractionBits + 1U)));
}

std::int32_t Spu::ReverbUpsample(int ch, bool on_output_frame) const
{
    const auto c_idx = static_cast<std::size_t>(ch);
    const std::uint32_t t = m_reverb.output_ticks[c_idx];
    if (on_output_frame)
    {
        return m_reverb.output_ring[c_idx][(t - kReverbUpDelay) & kReverbOutMask];
    }
    const std::uint32_t start = (t - static_cast<std::uint32_t>(kReverbUpTaps)) & kReverbOutMask;
    const std::int16_t* samples = &m_reverb.output_ring[c_idx][start];
    const std::int16_t* taps = kReverbFirTaps20.data();
    std::int32_t acc = 0;
    for (int i = 0; i < kReverbHalfTaps; ++i)
    {
        acc += static_cast<std::int32_t>(taps[i]) *
               (static_cast<std::int32_t>(samples[i]) +
                static_cast<std::int32_t>(samples[kReverbUpTaps - 1 - i]));
    }
    return core::Clamp16(acc >> kFractionBits);
}

std::pair<std::int32_t, std::int32_t> Spu::ReverbTick(std::int32_t in_left, std::int32_t in_right,
                                                      const ReverbBlockParams& rp)
{
    const std::uint32_t n = m_ticks;
    const int ch = static_cast<int>(n & 1U);
    const std::uint32_t parity = n & 1U;
    const std::uint32_t half_idx = (n >> 1U) & kReverbHalfMask;
    const auto s_left = static_cast<std::int16_t>(in_left);
    const auto s_right = static_cast<std::int16_t>(in_right);
    m_reverb.input_half[0][parity][half_idx] = s_left;
    m_reverb.input_half[0][parity][half_idx + kReverbHalfSize] = s_left;
    m_reverb.input_half[1][parity][half_idx] = s_right;
    m_reverb.input_half[1][parity][half_idx + kReverbHalfSize] = s_right;
    const std::int32_t ds = ReverbDownsample(ch, n - kReverbDownDelay);
    const std::uint32_t slot = m_reverb.output_ticks[static_cast<std::size_t>(ch)]++;
    const std::uint32_t out_idx = slot & kReverbOutMask;
    const std::int16_t rev_out = ReverbNetwork(ch, ds, rp);
    m_reverb.output_ring[static_cast<std::size_t>(ch)][out_idx] = rev_out;
    m_reverb.output_ring[static_cast<std::size_t>(ch)][out_idx + kReverbOutSize] = rev_out;
    if (ch == 1)
    {
        m_reverb.cursor += 2U;
        if (m_reverb.cursor >= kSpuRamSize || m_reverb.cursor < rp.base)
        {
            m_reverb.cursor = rp.base;
        }
    }
    return {ReverbUpsample(0, ch == 1), ReverbUpsample(1, ch == 0)};
}

void Spu::WriteCapture(std::uint32_t idx, std::int16_t value)
{
    WriteRamLe16(m_ram.data(), (idx * kCaptureStride) | m_capture_pos, value);
}

struct Spu::VoiceBlockCtx
{
    bool use_noise = false;
    bool use_pmon = false;
    bool record_prev = false;
    bool reverb_send = false;
    const std::int16_t* noise_buf = nullptr;
    std::int16_t* prev_voice_buf = nullptr;
    std::int32_t* dry_l = nullptr;
    std::int32_t* dry_r = nullptr;
    std::int32_t* rev_l = nullptr;
    std::int32_t* rev_r = nullptr;
    std::int16_t* cap_v1 = nullptr;
    std::int16_t* cap_v3 = nullptr;
};

void FillTrailingZeroes(std::int16_t* buf, int from, int block) noexcept
{
    if (buf != nullptr && from < block)
    {
        std::fill(buf + from, buf + block, std::int16_t{0});
    }
}

void RecordVoiceExtras(std::size_t voice, int i, std::int16_t sample, bool record_prev,
                       std::int16_t* prev_buf, std::int16_t* cap_v1, std::int16_t* cap_v3) noexcept
{
    if (record_prev)
    {
        prev_buf[i] = sample;
    }
    if (voice == 1U)
    {
        cap_v1[i] = sample;
    }
    else if (voice == kVoiceCapture3)
    {
        cap_v3[i] = sample;
    }
}

void AccumulateVoiceSample(std::int32_t* dry_l, std::int32_t* dry_r, std::int32_t* rev_l,
                           std::int32_t* rev_r, int i, std::int16_t s, std::int32_t vol_l_cur,
                           std::int32_t vol_r_cur, std::int32_t bus_gain, bool reverb_send) noexcept
{
    std::int32_t vl = (static_cast<std::int32_t>(s) * vol_l_cur) >> kFractionBits;
    std::int32_t vr = (static_cast<std::int32_t>(s) * vol_r_cur) >> kFractionBits;
    if (bus_gain != kMixGainUnityQ8)
    {
        vl = (vl * bus_gain) >> kMixGainShiftQ8;
        vr = (vr * bus_gain) >> kMixGainShiftQ8;
    }
    dry_l[i] += vl;
    dry_r[i] += vr;
    if (reverb_send)
    {
        rev_l[i] += vl;
        rev_r[i] += vr;
    }
}

struct Spu::VoiceBlockParams
{
    std::uint16_t reg_vl = 0U;
    std::uint16_t reg_vr = 0U;
    std::uint32_t pitch = 0U;
    std::uint32_t clamped_pitch = 0U;
    bool fixed_vl = false;
    bool fixed_vr = false;
    std::int16_t fixed_vl_val = 0;
    std::int16_t fixed_vr_val = 0;
    std::int32_t bus_gain = kMixGainUnityQ8;
};

Spu::VoiceBlockParams Spu::BuildVoiceBlockParams(std::size_t voice) const noexcept
{
    const std::size_t base = voice * kVoiceRegStride;
    const std::uint16_t reg_vl = m_regs[base + kVoiceVolL];
    const std::uint16_t reg_vr = m_regs[base + kVoiceVolR];
    const std::uint32_t pitch = m_regs[base + kVoicePitch];
    const bool fixed_vl = (reg_vl & kVolSweepBit) == 0U;
    const bool fixed_vr = (reg_vr & kVolSweepBit) == 0U;
    return VoiceBlockParams{
        .reg_vl = reg_vl,
        .reg_vr = reg_vr,
        .pitch = pitch,
        .clamped_pitch = std::min(pitch, kPitchMax),
        .fixed_vl = fixed_vl,
        .fixed_vr = fixed_vr,
        .fixed_vl_val = fixed_vl ? FixedVolume(reg_vl) : std::int16_t{0},
        .fixed_vr_val = fixed_vr ? FixedVolume(reg_vr) : std::int16_t{0},
        .bus_gain = ((m_music_voice_mask & (1U << voice)) != 0U) ? m_music_gain_q8 : m_sfx_gain_q8,
    };
}

template <bool ReverbSend>
void Spu::RenderSimpleVoiceChunk(std::size_t voice, int start, int count, const VoiceBlockCtx& ctx,
                                 std::int32_t vl_cur, std::int32_t vr_cur, std::uint32_t step)
{
    SpuVoice& v = m_voices[voice];
    const std::int16_t* const win = m_voice_window[voice].data();
    const std::int32_t env = v.env_level;
    std::uint32_t counter = v.counter;
    std::int32_t* const dl = ctx.dry_l + start;
    std::int32_t* const dr = ctx.dry_r + start;
    std::int32_t* const rl = ctx.rev_l + start;
    std::int32_t* const rr = ctx.rev_r + start;
    for (int k = 0; k < count; ++k)
    {
        const auto idx = static_cast<std::size_t>(counter >> kPitchShift);
        const std::int16_t raw = InterpolateGaussPtr(win + idx, counter);
        const auto s = static_cast<std::int32_t>(
            static_cast<std::int16_t>((static_cast<std::int32_t>(raw) * env) >> kFractionBits));
        const std::int32_t vl = (s * vl_cur) >> kFractionBits;
        const std::int32_t vr = (s * vr_cur) >> kFractionBits;
        dl[k] += vl;
        dr[k] += vr;
        if constexpr (ReverbSend)
        {
            rl[k] += vl;
            rr[k] += vr;
        }
        counter += step;
    }
    v.counter = counter;
}

namespace
{
int ComputeEnvRunLimit(std::int64_t env_wait, int rem, bool env_stuck) noexcept
{
    if (env_stuck)
    {
        return rem;
    }
    if (env_wait <= 1)
    {
        return 1;
    }
    return static_cast<int>(std::min<std::int64_t>(env_wait, rem));
}

void AdvanceStationaryWait(std::int64_t& env_wait, int rendered, std::int64_t stuck_cycles) noexcept
{
    if (rendered <= 0)
    {
        return;
    }
    if (env_wait > rendered)
    {
        env_wait -= rendered;
        return;
    }
    const std::int64_t left = (static_cast<std::int64_t>(rendered) - env_wait) % stuck_cycles;
    env_wait = (left == 0) ? stuck_cycles : (stuck_cycles - left);
}
}

bool Spu::AdvanceToReadyBlock(std::size_t voice)
{
    SpuVoice& v = m_voices[voice];
    while (v.counter >= kBlockCounterLimit)
    {
        v.counter -= kBlockCounterLimit;
        NextBlock(voice);
        if (v.ended)
        {
            return false;
        }
    }
    return true;
}

std::int64_t Spu::StationarySustainCycles(std::size_t voice) const noexcept
{
    const SpuVoice& v = m_voices[voice];
    if (v.env_phase != AdsrPhase::Sustain)
    {
        return 0;
    }
    const std::size_t base = voice * kVoiceRegStride;
    const RateParams sr =
        DecodeAdsrRate(AdsrPhase::Sustain, m_regs[base + kVoiceAdsr1], m_regs[base + kVoiceAdsr2]);
    const bool at_bound =
        (sr.decrease && v.env_level == 0) || (!sr.decrease && v.env_level == kLevelMax);
    return at_bound ? ComputeEnvelopeStep(sr, v.env_level).first : 0;
}

void Spu::EmitSimpleVoiceRun(std::size_t voice, int start, int run, const VoiceBlockCtx& ctx,
                             std::int32_t vl_cur, std::int32_t vr_cur, std::uint32_t step)
{
    SpuVoice& v = m_voices[voice];
    if (v.env_level == 0 || (vl_cur == 0 && vr_cur == 0))
    {
        v.counter += step * static_cast<std::uint32_t>(run);
        return;
    }
    if (ctx.reverb_send)
    {
        RenderSimpleVoiceChunk<true>(voice, start, run, ctx, vl_cur, vr_cur, step);
        return;
    }
    RenderSimpleVoiceChunk<false>(voice, start, run, ctx, vl_cur, vr_cur, step);
}

bool Spu::StepSimpleVoiceEnvelope(std::size_t voice, int run, std::int64_t& stuck_cycles)
{
    if (stuck_cycles > 0)
    {
        return true;
    }
    SpuVoice& v = m_voices[voice];
    v.env_wait -= run;
    if (v.env_wait > 0)
    {
        return true;
    }
    StepEnvelopeSlow(voice);
    if (v.env_phase == AdsrPhase::Off)
    {
        return false;
    }
    stuck_cycles = StationarySustainCycles(voice);
    return true;
}

void Spu::RenderSimpleVoiceBlock(std::size_t voice, int block, const VoiceBlockCtx& ctx,
                                 const VoiceBlockParams& p)
{
    SpuVoice& v = m_voices[voice];
    v.vol_l.current = p.fixed_vl_val;
    v.vol_r.current = p.fixed_vr_val;
    const std::uint32_t step = p.clamped_pitch;
    std::int64_t stuck_cycles = StationarySustainCycles(voice);

    int i = 0;
    while (i < block && AdvanceToReadyBlock(voice))
    {
        const int rem = block - i;
        const int until_block =
            (step == 0U) ? rem
                         : (static_cast<int>((kBlockCounterLimit - 1U - v.counter) / step) + 1);
        const int run =
            std::min({rem, until_block, ComputeEnvRunLimit(v.env_wait, rem, stuck_cycles > 0)});
        const std::uint32_t last_counter = v.counter + (static_cast<std::uint32_t>(run - 1) * step);
        v.pushed = static_cast<std::uint8_t>((last_counter >> kPitchShift) + 1U);
        EmitSimpleVoiceRun(voice, i, run, ctx, p.fixed_vl_val, p.fixed_vr_val, step);
        if (!StepSimpleVoiceEnvelope(voice, run, stuck_cycles))
        {
            return;
        }
        i += run;
    }

    if (stuck_cycles > 0)
    {
        AdvanceStationaryWait(v.env_wait, i, stuck_cycles);
    }
}

template <bool SimpleVoice>
bool Spu::RenderVoiceFrame(std::size_t voice, int i, const VoiceBlockCtx& ctx,
                           const VoiceBlockParams& p)
{
    SpuVoice& v = m_voices[voice];
    while (v.counter >= kBlockCounterLimit)
    {
        v.counter -= kBlockCounterLimit;
        NextBlock(voice);
        if (v.ended)
        {
            return false;
        }
    }
    const auto idx = static_cast<std::size_t>(v.counter >> kPitchShift);
    v.pushed = static_cast<std::uint8_t>(idx + 1U);
    const std::int16_t raw =
        (!SimpleVoice && ctx.use_noise)
            ? ctx.noise_buf[i]
            : InterpolateGaussPtr(m_voice_window[voice].data() + idx, v.counter);
    const auto s =
        static_cast<std::int16_t>((static_cast<std::int32_t>(raw) * v.env_level) >> kFractionBits);
    if constexpr (!SimpleVoice)
    {
        RecordVoiceExtras(voice, i, s, ctx.record_prev, ctx.prev_voice_buf, ctx.cap_v1, ctx.cap_v3);
    }
    if (--v.env_wait <= 0)
    {
        StepEnvelopeSlow(voice);
    }
    const auto modulated_pitch = [](std::uint32_t raw_pitch, std::int16_t prev) noexcept
    {
        const std::int32_t factor = static_cast<std::int32_t>(prev) + kPmonBias;
        const std::int32_t signed_pitch = static_cast<std::int16_t>(raw_pitch);
        const auto wrapped =
            static_cast<std::uint32_t>((signed_pitch * factor) >> kFractionBits) & kU16Mask;
        return wrapped >= kPitchMax ? kPitchMax : wrapped;
    };
    const std::uint32_t step = (!SimpleVoice && ctx.use_pmon)
                                   ? modulated_pitch(p.pitch, ctx.prev_voice_buf[i])
                                   : p.clamped_pitch;
    v.counter += step;
    const std::int32_t vl_cur = StepSweepAndCurrent(v.vol_l, p.reg_vl, p.fixed_vl, p.fixed_vl_val);
    const std::int32_t vr_cur = StepSweepAndCurrent(v.vol_r, p.reg_vr, p.fixed_vr, p.fixed_vr_val);
    AccumulateVoiceSample(ctx.dry_l, ctx.dry_r, ctx.rev_l, ctx.rev_r, i, s, vl_cur, vr_cur,
                          p.bus_gain, ctx.reverb_send);
    return v.env_phase != AdsrPhase::Off;
}

template <bool SimpleVoice>
void Spu::RenderVoiceBlockImpl(std::size_t voice, int block, const VoiceBlockCtx& ctx)
{
    const SpuVoice& v = m_voices[voice];
    std::int16_t* const zero_buf = (!SimpleVoice && ctx.record_prev) ? ctx.prev_voice_buf : nullptr;
    if (v.env_phase == AdsrPhase::Off || v.ended)
    {
        FillTrailingZeroes(zero_buf, 0, block);
        return;
    }
    const VoiceBlockParams p = BuildVoiceBlockParams(voice);
    const bool fast_simple =
        SimpleVoice && p.fixed_vl && p.fixed_vr && p.bus_gain == kMixGainUnityQ8;
    if (fast_simple)
    {
        RenderSimpleVoiceBlock(voice, block, ctx, p);
        return;
    }
    for (int i = 0; i < block; ++i)
    {
        if (!RenderVoiceFrame<SimpleVoice>(voice, i, ctx, p))
        {
            FillTrailingZeroes(zero_buf, v.ended ? i : (i + 1), block);
            return;
        }
    }
}

void Spu::RenderVoiceBlock(std::size_t voice, int block, const VoiceBlockCtx& ctx)
{
    if (!ctx.use_noise && !ctx.use_pmon && !ctx.record_prev && voice != 1U &&
        voice != kVoiceCapture3)
    {
        RenderVoiceBlockImpl<true>(voice, block, ctx);
    }
    else
    {
        RenderVoiceBlockImpl<false>(voice, block, ctx);
    }
}

namespace
{
std::int32_t VolumeToQ8(float volume) noexcept
{
    constexpr float kRoundHalf = 0.5F;
    const float clamped = std::clamp(volume, 0.0F, 1.0F);
    return static_cast<std::int32_t>((clamped * static_cast<float>(kMixGainUnityQ8)) + kRoundHalf);
}
} // namespace

void Spu::SetMusicVolume(float volume) noexcept
{
    m_music_gain_q8 = VolumeToQ8(volume);
}

void Spu::SetSfxVolume(float volume) noexcept
{
    m_sfx_gain_q8 = VolumeToQ8(volume);
}

void Spu::SetMusicVoiceMask(std::uint32_t mask) noexcept
{
    m_music_voice_mask = mask;
}

void Spu::MarkNextKeyOnMusic(std::size_t voice) noexcept
{
    if (voice < kSpuNumVoices)
    {
        m_next_keyon_music_mask |= (1U << voice);
    }
}

struct Spu::MixBlockParams
{
    bool unmuted = false;
    bool cd_enable = false;
    bool cd_reverb = false;
    bool fixed_ml = false;
    bool fixed_mr = false;
    bool reverb_active = false;
    std::uint16_t reg_cd_l = 0U;
    std::uint16_t reg_cd_r = 0U;
    std::uint16_t reg_rev_l = 0U;
    std::uint16_t reg_rev_r = 0U;
    std::uint16_t reg_main_l = 0U;
    std::uint16_t reg_main_r = 0U;
    std::int16_t fixed_ml_val = 0;
    std::int16_t fixed_mr_val = 0;
    std::int32_t music_gain_q8 = kMixGainUnityQ8;
};

void Spu::MixOneFrame(std::int16_t* out, std::size_t idx, const MixBlockParams& p,
                      const ReverbBlockParams& rp, std::int32_t dl, std::int32_t dr,
                      std::int32_t rl, std::int32_t rr, std::int16_t cd_l, std::int16_t cd_r,
                      std::int16_t cap_v1, std::int16_t cap_v3)
{
    if (p.cd_enable)
    {
        std::int32_t cm_l = Mul15(cd_l, p.reg_cd_l);
        std::int32_t cm_r = Mul15(cd_r, p.reg_cd_r);
        if (p.music_gain_q8 != kMixGainUnityQ8)
        {
            cm_l = (cm_l * p.music_gain_q8) >> kMixGainShiftQ8;
            cm_r = (cm_r * p.music_gain_q8) >> kMixGainShiftQ8;
        }
        dl += cm_l;
        dr += cm_r;
        if (p.cd_reverb)
        {
            rl += cm_l;
            rr += cm_r;
        }
    }
    const auto [ro_l, ro_r] =
        p.reverb_active ? ReverbTick(core::Clamp16(rl), core::Clamp16(rr), rp) : std::pair{0, 0};
    const std::int32_t ml_cur =
        StepSweepAndCurrent(m_main_vol_l, p.reg_main_l, p.fixed_ml, p.fixed_ml_val);
    const std::int32_t mr_cur =
        StepSweepAndCurrent(m_main_vol_r, p.reg_main_r, p.fixed_mr, p.fixed_mr_val);
    out[idx * 2U] =
        core::Clamp16(((core::Clamp16(dl) * ml_cur) >> kFractionBits) + Mul15(ro_l, p.reg_rev_l));
    out[(idx * 2U) + 1U] =
        core::Clamp16(((core::Clamp16(dr) * mr_cur) >> kFractionBits) + Mul15(ro_r, p.reg_rev_r));
    WriteCapture(0U, cd_l);
    WriteCapture(1U, cd_r);
    WriteCapture(2U, cap_v1);
    WriteCapture(kCaptureSlotV3, cap_v3);
    m_capture_pos = static_cast<std::uint16_t>((m_capture_pos + 2U) & kCaptureMask);
    ++m_ticks;
}

Spu::MixBlockParams Spu::BuildMixBlockParams() const noexcept
{
    const std::uint16_t spucnt = m_regs[kRegSpuCnt];
    const std::uint16_t reg_rev_l = m_regs[kRegRevVolL];
    const std::uint16_t reg_rev_r = m_regs[kRegRevVolR];
    const std::uint16_t reg_main_l = m_regs[kRegMainVolL];
    const std::uint16_t reg_main_r = m_regs[kRegMainVolR];
    const bool fixed_ml = (reg_main_l & kVolSweepBit) == 0U;
    const bool fixed_mr = (reg_main_r & kVolSweepBit) == 0U;
    return MixBlockParams{
        .unmuted = (spucnt & kCntMuteSpu) != 0U,
        .cd_enable = (spucnt & kCntCdEnable) != 0U,
        .cd_reverb = (spucnt & kCntCdReverb) != 0U,
        .fixed_ml = fixed_ml,
        .fixed_mr = fixed_mr,
        .reverb_active = (spucnt & kCntRevMasterEnable) != 0U || reg_rev_l != 0U || reg_rev_r != 0U,
        .reg_cd_l = m_regs[kRegCdVolL],
        .reg_cd_r = m_regs[kRegCdVolR],
        .reg_rev_l = reg_rev_l,
        .reg_rev_r = reg_rev_r,
        .reg_main_l = reg_main_l,
        .reg_main_r = reg_main_r,
        .fixed_ml_val = fixed_ml ? FixedVolume(reg_main_l) : std::int16_t{0},
        .fixed_mr_val = fixed_mr ? FixedVolume(reg_main_r) : std::int16_t{0},
        .music_gain_q8 = m_music_gain_q8,
    };
}

void Spu::MixBlockOutput(std::int16_t* out, int block, const std::int32_t* dry_l,
                         const std::int32_t* dry_r, const std::int32_t* rev_l,
                         const std::int32_t* rev_r, const std::int16_t* cd_pcm,
                         const std::int16_t* cap_v1, const std::int16_t* cap_v3)
{
    const MixBlockParams params = BuildMixBlockParams();
    const ReverbBlockParams rp =
        params.reverb_active ? BuildReverbBlockParams() : ReverbBlockParams{};
    const std::int32_t mute_mask = params.unmuted ? -1 : 0;
    for (int i = 0; i < block; ++i)
    {
        const auto idx = static_cast<std::size_t>(i);
        MixOneFrame(out, idx, params, rp, dry_l[idx] & mute_mask, dry_r[idx] & mute_mask,
                    rev_l[idx] & mute_mask, rev_r[idx] & mute_mask, cd_pcm[idx * 2U],
                    cd_pcm[(idx * 2U) + 1U], cap_v1[idx], cap_v3[idx]);
    }
    const std::uint16_t half = (m_capture_pos & kCaptureHalfBit) != 0U ? kStatCaptureHalf : 0U;
    SetRegRaw(kRegSpuStat,
              static_cast<std::uint16_t>((m_regs[kRegSpuStat] & ~kStatCaptureHalf) | half));
    SetRegRaw(kRegMainVolCurL, static_cast<std::uint16_t>(m_main_vol_l.current));
    SetRegRaw(kRegMainVolCurR, static_cast<std::uint16_t>(m_main_vol_r.current));
}

void Spu::FillNoiseBuffer(int block, std::uint32_t noise_mask, std::int16_t* noise_buf)
{
    if ((noise_mask & m_active_mask) == 0U)
    {
        AdvanceNoiseSilent(block);
        return;
    }
    for (int i = 0; i < block; ++i)
    {
        noise_buf[i] = StepNoise();
    }
}

void Spu::RenderActiveVoices(int block, std::int32_t* dry_l, std::int32_t* dry_r,
                             std::int32_t* rev_l, std::int32_t* rev_r, std::int16_t* cap_v1,
                             std::int16_t* cap_v3)
{
    std::array<std::int16_t, kBlockMaxFrames> prev_voice{};
    std::array<std::int16_t, kBlockMaxFrames> noise_buf{};
    const auto mask32 = [&](std::size_t lo, std::size_t hi)
    {
        return static_cast<std::uint32_t>(m_regs[lo]) |
               (static_cast<std::uint32_t>(m_regs[hi]) << kHalfwordBits);
    };
    const std::uint32_t pmon_mask = mask32(kRegPmonLo, kRegPmonHi);
    const std::uint32_t noise_mask = mask32(kRegNonLo, kRegNonHi);
    const std::uint32_t rev_mask = mask32(kRegEonLo, kRegEonHi);
    FillNoiseBuffer(block, noise_mask, noise_buf.data());
    std::uint32_t active = m_active_mask;
    std::size_t last_recorded = kSpuNumVoices;
    while (active != 0U)
    {
        const auto voice = static_cast<std::size_t>(std::countr_zero(active));
        active &= (active - 1U);
        const bool use_pmon = (voice > 0U) && ((pmon_mask & (1U << voice)) != 0U);
        if (use_pmon && last_recorded != voice - 1U)
        {
            prev_voice.fill(0);
        }
        const bool record_prev =
            (voice + 1U < kSpuNumVoices) && ((pmon_mask & (1U << (voice + 1U))) != 0U);
        const VoiceBlockCtx ctx{
            .use_noise = (noise_mask & (1U << voice)) != 0U,
            .use_pmon = use_pmon,
            .record_prev = record_prev,
            .reverb_send = (rev_mask & (1U << voice)) != 0U,
            .noise_buf = noise_buf.data(),
            .prev_voice_buf = prev_voice.data(),
            .dry_l = dry_l,
            .dry_r = dry_r,
            .rev_l = rev_l,
            .rev_r = rev_r,
            .cap_v1 = cap_v1,
            .cap_v3 = cap_v3,
        };
        RenderVoiceBlock(voice, block, ctx);
        last_recorded = record_prev ? voice : last_recorded;
    }
}

void Spu::RenderBlock(std::int16_t* out, int block, SpuCdPullFn cd_pull)
{
    const auto block_u = static_cast<std::size_t>(block);
    std::array<std::int32_t, kBlockMaxFrames> dry_l;
    std::array<std::int32_t, kBlockMaxFrames> dry_r;
    std::array<std::int32_t, kBlockMaxFrames> rev_l;
    std::array<std::int32_t, kBlockMaxFrames> rev_r;
    std::array<std::int16_t, kBlockMaxFrames> cap_v1;
    std::array<std::int16_t, kBlockMaxFrames> cap_v3;
    std::array<std::int16_t, kBlockMaxFrames * 2U> cd_pcm;

    std::memset(dry_l.data(), 0, block_u * sizeof(std::int32_t));
    std::memset(dry_r.data(), 0, block_u * sizeof(std::int32_t));
    std::memset(rev_l.data(), 0, block_u * sizeof(std::int32_t));
    std::memset(rev_r.data(), 0, block_u * sizeof(std::int32_t));
    std::memset(cap_v1.data(), 0, block_u * sizeof(std::int16_t));
    std::memset(cap_v3.data(), 0, block_u * sizeof(std::int16_t));

    const std::size_t cd_got = (cd_pull != nullptr) ? cd_pull(cd_pcm.data(), block_u) : 0U;
    if (cd_got < block_u)
    {
        std::memset(&cd_pcm[cd_got * 2U], 0, (block_u - cd_got) * 2U * sizeof(std::int16_t));
    }
    RenderActiveVoices(block, dry_l.data(), dry_r.data(), rev_l.data(), rev_r.data(), cap_v1.data(),
                       cap_v3.data());
    MixBlockOutput(out, block, dry_l.data(), dry_r.data(), rev_l.data(), rev_r.data(),
                   cd_pcm.data(), cap_v1.data(), cap_v3.data());
}

void Spu::PullSamples(std::int16_t* out, int frames, SpuCdPullFn cd_pull)
{
    if (frames <= 0)
    {
        return;
    }
    if (!m_initialized)
    {
        std::memset(out, 0, static_cast<std::size_t>(frames) * 2U * sizeof(std::int16_t));
        return;
    }
    int done = 0;
    while (done < frames)
    {
        const int block = std::min(frames - done, static_cast<int>(kBlockMaxFrames));
        RenderBlock(out + (static_cast<std::size_t>(done) * 2U), block, cd_pull);
        done += block;
    }
}

std::uint32_t Spu::ActiveVoiceCount() const
{
    return m_initialized ? static_cast<std::uint32_t>(std::popcount(m_active_mask)) : 0U;
}

std::size_t Spu::SnapshotSize()
{
    return sizeof(SpuSnapshotPod);
}

namespace
{
void CaptureReverbSnapshot(const SpuReverbState& src, SpuReverbSnapshot& dst) noexcept
{
    dst.cursor = src.cursor;
    dst.output_ticks = src.output_ticks;
    for (std::size_t idx = 0U; idx < kReverbInSize; ++idx)
    {
        dst.input_ring[idx][0] = src.input_half[0][idx & 1U][idx >> 1U];
        dst.input_ring[idx][1] = src.input_half[1][idx & 1U][idx >> 1U];
    }
    for (std::size_t c = 0U; c < 2U; ++c)
    {
        for (std::size_t idx = 0U; idx < kReverbOutSize; ++idx)
        {
            dst.output_ring[c][idx] = src.output_ring[c][idx];
        }
    }
}

void RestoreReverbSnapshot(const SpuReverbSnapshot& src, SpuReverbState& dst) noexcept
{
    dst.cursor = src.cursor;
    dst.output_ticks = src.output_ticks;
    for (std::size_t idx = 0U; idx < kReverbInSize; ++idx)
    {
        const auto s0 = static_cast<std::int16_t>(src.input_ring[idx][0]);
        const auto s1 = static_cast<std::int16_t>(src.input_ring[idx][1]);
        const std::size_t p = idx & 1U;
        const std::size_t h = idx >> 1U;
        dst.input_half[0][p][h] = s0;
        dst.input_half[0][p][h + kReverbHalfSize] = s0;
        dst.input_half[1][p][h] = s1;
        dst.input_half[1][p][h + kReverbHalfSize] = s1;
    }
    for (std::size_t c = 0U; c < 2U; ++c)
    {
        for (std::size_t idx = 0U; idx < kReverbOutSize; ++idx)
        {
            const std::int16_t val = src.output_ring[c][idx];
            dst.output_ring[c][idx] = val;
            dst.output_ring[c][idx + kReverbOutSize] = val;
        }
    }
}
}

void DecodeAdpcmBlock(const std::uint8_t* block, std::int16_t& prev1, std::int16_t& prev2,
                      std::array<std::int16_t, kAdpcmBlockSamples>& out) noexcept
{
    DecodeAdpcmBlockImpl(block, prev1, prev2, out.data());
}

bool Spu::CaptureSnapshot(void* dst, std::size_t size) const
{
    if (!m_initialized || dst == nullptr || size != sizeof(SpuSnapshotPod))
    {
        return false;
    }
    static_assert(std::is_standard_layout_v<SpuSnapshotPod>);
    auto* const out = static_cast<std::uint8_t*>(dst);
    std::memset(out, 0, offsetof(SpuSnapshotPod, ram));
    std::array<SpuVoice, kSpuNumVoices> voices = m_voices;
    for (std::size_t v = 0U; v < kSpuNumVoices; ++v)
    {
        const auto& w = m_voice_window[v];
        std::memcpy(voices[v].samples.data(), w.data() + kVoiceWindowPrefix,
                    kAdpcmBlockSamples * sizeof(std::int16_t));
        if (voices[v].pushed > 0U && voices[v].pushed <= kAdpcmBlockSamples)
        {
            const std::size_t idx = static_cast<std::size_t>(voices[v].pushed) - 1U;
            voices[v].history[0] = w[idx];
            voices[v].history[1] = w[idx + 1U];
            voices[v].history[2] = w[idx + 2U];
            voices[v].history[kGaussLastTap] = w[idx + kGaussLastTap];
        }
    }
    SpuReverbSnapshot reverb{};
    CaptureReverbSnapshot(m_reverb, reverb);
    const auto put = [out](std::size_t off, const auto& val) noexcept
    { std::memcpy(out + off, &val, sizeof(val)); };
    put(offsetof(SpuSnapshotPod, voices), voices);
    put(offsetof(SpuSnapshotPod, main_vol_l), m_main_vol_l);
    put(offsetof(SpuSnapshotPod, main_vol_r), m_main_vol_r);
    put(offsetof(SpuSnapshotPod, active_mask), m_active_mask);
    put(offsetof(SpuSnapshotPod, transfer_addr), m_transfer_addr);
    put(offsetof(SpuSnapshotPod, ticks), m_ticks);
    put(offsetof(SpuSnapshotPod, noise_timer), m_noise_timer);
    put(offsetof(SpuSnapshotPod, reverb), reverb);
    put(offsetof(SpuSnapshotPod, capture_pos), m_capture_pos);
    put(offsetof(SpuSnapshotPod, noise_level), m_noise_level);
    put(offsetof(SpuSnapshotPod, regs), m_regs);
    put(offsetof(SpuSnapshotPod, ram), m_ram);
    return true;
}

bool Spu::RestoreSnapshot(const void* src, std::size_t size)
{
    if (src == nullptr || size != sizeof(SpuSnapshotPod))
    {
        return false;
    }
    static_assert(std::is_standard_layout_v<SpuSnapshotPod>);
    const auto* const in = static_cast<const std::uint8_t*>(src);
    if (!m_initialized)
    {
        Init();
    }
    const auto get = [in](std::size_t off, auto& val) noexcept
    { std::memcpy(&val, in + off, sizeof(val)); };
    SpuReverbSnapshot reverb{};
    std::uint32_t active_mask = 0U;
    std::uint32_t transfer_addr = 0U;
    std::uint16_t capture_pos = 0U;
    get(offsetof(SpuSnapshotPod, voices), m_voices);
    get(offsetof(SpuSnapshotPod, main_vol_l), m_main_vol_l);
    get(offsetof(SpuSnapshotPod, main_vol_r), m_main_vol_r);
    get(offsetof(SpuSnapshotPod, active_mask), active_mask);
    get(offsetof(SpuSnapshotPod, transfer_addr), transfer_addr);
    get(offsetof(SpuSnapshotPod, ticks), m_ticks);
    get(offsetof(SpuSnapshotPod, noise_timer), m_noise_timer);
    get(offsetof(SpuSnapshotPod, reverb), reverb);
    get(offsetof(SpuSnapshotPod, capture_pos), capture_pos);
    get(offsetof(SpuSnapshotPod, noise_level), m_noise_level);
    get(offsetof(SpuSnapshotPod, regs), m_regs);
    get(offsetof(SpuSnapshotPod, ram), m_ram);
    m_active_mask = active_mask & ((1U << kSpuNumVoices) - 1U);
    m_transfer_addr = transfer_addr & kRamMask;
    m_capture_pos = static_cast<std::uint16_t>(capture_pos & kCaptureMask);
    for (std::size_t v = 0U; v < kSpuNumVoices; ++v)
    {
        RebuildVoiceWindow(v);
    }
    RestoreReverbSnapshot(reverb, m_reverb);
    const std::uint32_t base = ReverbBase();
    if (m_reverb.cursor < base || m_reverb.cursor >= kSpuRamSize)
    {
        m_reverb.cursor = base;
    }
    m_reverb.cursor &= ~1U;
    SyncExternalRegs();
    return true;
}

Spu& GlobalSpu()
{
    return ActiveConsole()->spu;
}

void SetGlobalSpuWriteObserver(SpuWriteObserver observer, void* user)
{
    s_write_observer = observer;
    s_write_observer_user = user;
}

}

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    void PsxBackend_SpuInit(void)
    {
        psx::GlobalSpu().Init();
    }

    void PsxBackend_SpuReset(int hot)
    {
        psx::GlobalSpu().Reset(hot != 0);
    }

    void PsxBackend_SpuBindExternalRegs(unsigned short* regs)
    {
        psx::GlobalSpu().BindExternalRegs(regs);
    }

    void PsxBackend_SpuWrite(unsigned int reg_offset, unsigned short value)
    {
        if (psx::s_write_observer != nullptr)
        {
            psx::s_write_observer(reg_offset, value, psx::s_write_observer_user);
        }
        psx::GlobalSpu().WriteReg(reg_offset, value);
    }

    unsigned short PsxBackend_SpuRead(unsigned int reg_offset)
    {
        return psx::GlobalSpu().ReadReg(reg_offset);
    }

    void PsxBackend_SpuSetTransferAddr(unsigned int addr)
    {
        psx::GlobalSpu().SetTransferAddr(addr);
    }

    unsigned int PsxBackend_SpuGetTransferAddr(void)
    {
        return psx::GlobalSpu().GetTransferAddr();
    }

    void PsxBackend_SpuFifoWrite(unsigned short word)
    {
        psx::GlobalSpu().FifoWrite(word);
    }

    void PsxBackend_SpuFifoWriteBulk(const unsigned char* src, unsigned int size)
    {
        psx::GlobalSpu().FifoWriteBulk(src, size);
    }

    void PsxBackend_SpuMemRead(unsigned int offset, void* dst, unsigned int size)
    {
        psx::GlobalSpu().MemRead(offset, dst, size);
    }

    void PsxBackend_SpuMemWrite(unsigned int offset, const void* src, unsigned int size)
    {
        psx::GlobalSpu().MemWrite(offset, src, size);
    }

    void PsxBackend_SpuPullSamples(short* out, int num_frames)
    {
        psx::GlobalSpu().PullSamples(out, num_frames, psx::XaPullSamples);
    }

    unsigned char* PsxBackend_SpuGetRam(void)
    {
        return psx::GlobalSpu().Ram();
    }

    void PsxBackend_SpuFlushCdRing(void) {}

    unsigned PsxBackend_SpuActiveVoiceCount(void)
    {
        return psx::GlobalSpu().ActiveVoiceCount();
    }

    std::size_t PsxBackend_SpuSnapshotSize(void)
    {
        return psx::Spu::SnapshotSize();
    }

    int PsxBackend_SpuCaptureSnapshot(void* dst, std::size_t size)
    {
        return psx::GlobalSpu().CaptureSnapshot(dst, size) ? 1 : 0;
    }

    int PsxBackend_SpuRestoreSnapshot(const void* src, std::size_t size)
    {
        return psx::GlobalSpu().RestoreSnapshot(src, size) ? 1 : 0;
    }

    void Psx_SpuSetMusicVoiceMask(std::uint32_t mask)
    {
        psx::GlobalSpu().SetMusicVoiceMask(mask);
    }

    void Psx_SpuMarkNextKeyOnMusic(int voice)
    {
        if (voice >= 0)
        {
            psx::GlobalSpu().MarkNextKeyOnMusic(static_cast<std::size_t>(voice));
        }
    }
}
// NOLINTEND(readability-identifier-naming)
