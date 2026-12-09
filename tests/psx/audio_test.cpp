#include "psx/cd_xa.h"
#include "psx/resampler.h"
#include "psx/spu.h"

#include "../test_util.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <numbers>
#include <vector>

#define CHECK(...) ::psx::test::Check((__VA_ARGS__), #__VA_ARGS__, __FILE__, __LINE__)

namespace psx::test
{
namespace
{
int s_failures = 0;

void Check(bool ok, const char* what, const char* file, int line)
{
    if (!ok)
    {
        std::fprintf(stderr, "%s:%d: FAILED: %s\n", file, line, what);
        ++s_failures;
    }
}

constexpr std::uint32_t kVoiceStride = 0x10U;
constexpr std::uint32_t kRegRevVolL = 0x184U;
constexpr std::uint32_t kRegRevVolR = 0x186U;
constexpr std::uint32_t kRegKeyOnLo = 0x188U;
constexpr std::uint32_t kRegKeyOffLo = 0x18CU;
constexpr std::uint32_t kRegPmonLo = 0x190U;
constexpr std::uint32_t kRegNonLo = 0x194U;
constexpr std::uint32_t kRegEonLo = 0x198U;
constexpr std::uint32_t kRegEndxLo = 0x19CU;
constexpr std::uint32_t kRegRevBase = 0x1A2U;
constexpr std::uint32_t kRegSpuCnt = 0x1AAU;
constexpr std::uint32_t kRegMainVolL = 0x180U;
constexpr std::uint32_t kRegMainVolCurL = 0x1B8U;
constexpr std::uint32_t kRegRevStart = 0x1C0U;

std::array<std::uint8_t, 16> MakeAdpcmBlock(std::uint8_t shift_filter, std::uint8_t flags,
                                            std::uint8_t nibble_byte)
{
    std::array<std::uint8_t, 16> blk{};
    blk[0] = shift_filter;
    blk[1] = flags;
    std::memset(&blk[2], nibble_byte, 14U);
    return blk;
}

void SetupBasicVoice(Spu& spu, std::uint32_t voice, std::uint32_t addr, std::uint16_t pitch,
                     std::uint16_t adsr1, std::uint16_t adsr2)
{
    const std::uint32_t base = voice * kVoiceStride;
    spu.WriteReg(base + 0x00U, 0x3FFFU);
    spu.WriteReg(base + 0x02U, 0x3FFFU);
    spu.WriteReg(base + 0x04U, pitch);
    spu.WriteReg(base + 0x06U, static_cast<std::uint16_t>(addr >> 3U));
    spu.WriteReg(base + 0x08U, adsr1);
    spu.WriteReg(base + 0x0AU, adsr2);
    spu.WriteReg(base + 0x0EU, static_cast<std::uint16_t>(addr >> 3U));
}

std::array<std::int16_t, 128> RenderSingleBlockVoice(std::uint8_t shift_filter,
                                                     std::uint8_t nibble_byte)
{
    auto spu_owner = test_util::MakeOnHeap<Spu>();
    Spu& spu = *spu_owner;
    spu.Init();
    const auto blk = MakeAdpcmBlock(shift_filter, 0x03U, nibble_byte);
    spu.MemWrite(0x1000U, blk.data(), 16U);
    SetupBasicVoice(spu, 0U, 0x1000U, 0x1000U, 0x00FFU, 0x0000U);
    spu.WriteReg(kRegKeyOnLo, 1U);
    spu.WriteReg(0x0CU, 0x7FFFU);
    std::array<std::int16_t, 128> out{};
    spu.PullSamples(out.data(), 64, nullptr);
    return out;
}

void TestSpuAdpcmGoldenAndFullBlock()
{
    // Reserved shift 13..15 -> 9; reserved filter 5..15 -> 0.
    const auto out_s15 = RenderSingleBlockVoice(0x0FU, 0x44U);
    const auto out_s9 = RenderSingleBlockVoice(0x09U, 0x44U);
    CHECK(out_s15 == out_s9);
    CHECK(std::ranges::any_of(out_s15, [](std::int16_t s) { return s != 0; }));
    CHECK(RenderSingleBlockVoice(0x74U, 0x22U) == RenderSingleBlockVoice(0x04U, 0x22U));

    // Full 28-sample end-block completion (no chop-off at sample 20!).
    auto spu_end_owner = test_util::MakeOnHeap<Spu>();
    Spu& spu_end = *spu_end_owner;
    spu_end.Init();
    const auto blk_end = MakeAdpcmBlock(0x04U, 0x01U, 0x44U);
    spu_end.MemWrite(0x2000U, blk_end.data(), 16U);
    SetupBasicVoice(spu_end, 0U, 0x2000U, 0x1000U, 0x00FFU, 0x0000U);
    spu_end.WriteReg(kRegKeyOnLo, 1U);
    spu_end.WriteReg(0x0CU, 0x7FFFU);
    std::array<std::int16_t, 80> end_out{};
    spu_end.PullSamples(end_out.data(), 40, nullptr);
    CHECK(end_out[std::size_t{24U} * 2U] != 0);
    CHECK(end_out[std::size_t{26U} * 2U] != 0);
    CHECK(end_out[std::size_t{32U} * 2U] == 0);
    CHECK(spu_end.ActiveVoiceCount() == 0U);
    CHECK((spu_end.ReadReg(kRegEndxLo) & 1U) != 0U);
}

void TestSpuGaussAndPitchClamp()
{
    auto spu_owner = test_util::MakeOnHeap<Spu>();
    Spu& spu = *spu_owner;
    spu.Init();
    const auto dc = MakeAdpcmBlock(0x04U, 0x03U, 0x44U);
    spu.MemWrite(0x1000U, dc.data(), 16U);
    SetupBasicVoice(spu, 0U, 0x1000U, 0x1234U, 0x00FFU, 0x0000U);
    spu.WriteReg(kRegKeyOnLo, 1U);
    spu.WriteReg(0x0CU, 0x7FFFU);
    std::array<std::int16_t, 128> pcm{};
    spu.PullSamples(pcm.data(), 64, nullptr);
    for (std::size_t i = 10U; i < 64U; ++i)
    {
        CHECK(std::abs(static_cast<int>(pcm[i * 2U]) - 1024) <= 12);
    }

    auto spu_hi_owner = test_util::MakeOnHeap<Spu>();
    Spu& spu_hi = *spu_hi_owner;
    auto spu_max_owner = test_util::MakeOnHeap<Spu>();
    Spu& spu_max = *spu_max_owner;
    spu_hi.Init();
    spu_max.Init();
    const auto ramp = MakeAdpcmBlock(0x14U, 0x03U, 0x12U);
    spu_hi.MemWrite(0x1000U, ramp.data(), 16U);
    spu_max.MemWrite(0x1000U, ramp.data(), 16U);
    SetupBasicVoice(spu_hi, 0U, 0x1000U, 0xFFFFU, 0x00FFU, 0x0000U);
    SetupBasicVoice(spu_max, 0U, 0x1000U, 0x4000U, 0x00FFU, 0x0000U);
    spu_hi.WriteReg(kRegKeyOnLo, 1U);
    spu_max.WriteReg(kRegKeyOnLo, 1U);
    spu_hi.WriteReg(0x0CU, 0x7FFFU);
    spu_max.WriteReg(0x0CU, 0x7FFFU);
    std::array<std::int16_t, 64> o1{};
    std::array<std::int16_t, 64> o2{};
    spu_hi.PullSamples(o1.data(), 32, nullptr);
    spu_max.PullSamples(o2.data(), 32, nullptr);
    CHECK(o1 == o2);
}

void TestSpuAdsrCurve()
{
    auto spu_owner = test_util::MakeOnHeap<Spu>();
    Spu& spu = *spu_owner;
    spu.Init();
    const auto dc = MakeAdpcmBlock(0x04U, 0x03U, 0x44U);
    spu.MemWrite(0x1000U, dc.data(), 16U);
    const std::uint16_t adsr1 = 0x8000U | (8U << 10U) | (4U << 4U) | 7U;
    const std::uint16_t adsr2 = 0x0026U;
    SetupBasicVoice(spu, 0U, 0x1000U, 0x1000U, adsr1, adsr2);
    spu.WriteReg(kRegKeyOnLo, 1U);
    std::array<std::int16_t, 512> scratch{};
    spu.PullSamples(scratch.data(), 256, nullptr);
    const std::uint16_t env = spu.ReadReg(0x0CU);
    CHECK(env > 0U && env <= 0x7FFFU);

    spu.WriteReg(kRegKeyOffLo, 1U);
    for (int b = 0; b < 32; ++b)
    {
        spu.PullSamples(scratch.data(), 256, nullptr);
        CHECK(static_cast<std::int16_t>(spu.ReadReg(0x0CU)) >= 0);
    }
    CHECK(spu.ReadReg(0x0CU) == 0U);
    CHECK(spu.ActiveVoiceCount() == 0U);
}

void TestSpuNoisePmonSweep()
{
    auto spu_owner = test_util::MakeOnHeap<Spu>();
    Spu& spu = *spu_owner;
    spu.Init();
    const auto osc = MakeAdpcmBlock(0x02U, 0x03U, 0x79U);
    spu.MemWrite(0x1100U, osc.data(), 16U);
    std::array<std::int16_t, 512> scratch{};

    SetupBasicVoice(spu, 0U, 0x1100U, 0x1000U, 0x00FFU, 0x0000U);
    spu.WriteReg(kRegSpuCnt, 0xC001U | (15U << 10U));
    spu.WriteReg(kRegNonLo, 1U);
    spu.WriteReg(kRegKeyOnLo, 1U);
    spu.WriteReg(0x0CU, 0x7FFFU);
    spu.PullSamples(scratch.data(), 128, nullptr);
    int noise_changes = 0;
    for (std::size_t i = 2U; i < 256U; i += 2U)
    {
        if (scratch[i] != scratch[i - 2U])
        {
            ++noise_changes;
        }
    }
    CHECK(noise_changes > 16);

    spu.WriteReg(kRegNonLo, 0U);
    SetupBasicVoice(spu, 1U, 0x1100U, 0x1000U, 0x00FFU, 0x0000U);
    spu.WriteReg(kRegPmonLo, 0x0003U);
    spu.WriteReg(kRegKeyOnLo, 0x0003U);
    spu.WriteReg(0x0CU, 0x7FFFU);
    spu.WriteReg(0x1CU, 0x7FFFU);
    spu.PullSamples(scratch.data(), 128, nullptr);
    CHECK(std::ranges::any_of(scratch, [](std::int16_t s) { return s != 0; }));

    spu.WriteReg(kRegMainVolL, 0xA010U);
    const std::uint16_t cur_before = spu.ReadReg(kRegMainVolCurL);
    spu.PullSamples(scratch.data(), 256, nullptr);
    CHECK(spu.ReadReg(kRegMainVolCurL) < cur_before);
}

void ConfigureRoomReverb(Spu& spu, std::uint16_t base_reg)
{
    static constexpr std::array<std::uint16_t, 32> kRoomRegs = {
        0x007DU, 0x005BU, 0x6D80U, 0x54B8U, 0xBED0U, 0x0000U, 0x0000U, 0xBA80U,
        0x5800U, 0x5300U, 0x04D6U, 0x0333U, 0x03F0U, 0x0227U, 0x0374U, 0x01EFU,
        0x0334U, 0x01B5U, 0x0000U, 0x0000U, 0x0000U, 0x0000U, 0x0000U, 0x0000U,
        0x0000U, 0x0000U, 0x01B4U, 0x0136U, 0x00B8U, 0x005CU, 0x8000U, 0x8000U,
    };
    for (std::size_t i = 0U; i < kRoomRegs.size(); ++i)
    {
        spu.WriteReg(kRegRevStart + static_cast<std::uint32_t>(i * 2U), kRoomRegs[i]);
    }
    spu.WriteReg(kRegRevBase, base_reg);
    spu.WriteReg(kRegRevVolL, 0x4000U);
    spu.WriteReg(kRegRevVolR, 0x4000U);
    spu.WriteReg(kRegSpuCnt, 0xC081U);
    spu.WriteReg(kRegEonLo, 1U);
}

void TestSpuReverbWrapAndSnapshot()
{
    auto spu_owner = test_util::MakeOnHeap<Spu>();
    Spu& spu = *spu_owner;
    spu.Init();
    constexpr std::uint16_t kRoomBaseReg = 0xFB28U;
    constexpr std::uint32_t kRoomBaseBytes = static_cast<std::uint32_t>(kRoomBaseReg) << 3U;
    constexpr std::uint32_t kSentinelStart = 0x70000U;
    constexpr std::uint8_t kSentinel = 0xA5U;
    std::memset(spu.Ram() + kSentinelStart, kSentinel, kRoomBaseBytes - kSentinelStart);
    ConfigureRoomReverb(spu, kRoomBaseReg);

    const auto tone = MakeAdpcmBlock(0x04U, 0x03U, 0x44U);
    spu.MemWrite(0x1000U, tone.data(), 16U);
    SetupBasicVoice(spu, 0U, 0x1000U, 0x1000U, 0x00FFU, 0x0000U);
    spu.WriteReg(kRegKeyOnLo, 1U);
    spu.WriteReg(0x0CU, 0x7FFFU);

    std::array<std::int16_t, 512> buf{};
    for (int iter = 0; iter < 200; ++iter)
    {
        spu.PullSamples(buf.data(), 256, nullptr);
    }
    const bool intact = std::all_of(spu.Ram() + kSentinelStart, spu.Ram() + kRoomBaseBytes,
                                    [](std::uint8_t b) { return b == kSentinel; });
    CHECK(intact);

    spu.WriteReg(kRegRevStart + 4U, 0xC000U);
    spu.PullSamples(buf.data(), 256, nullptr);
    CHECK(spu.Ram()[kRoomBaseBytes - 1U] == kSentinel);

    std::vector<std::uint8_t> snap(Spu::SnapshotSize());
    CHECK(spu.CaptureSnapshot(snap.data(), snap.size()));
    std::array<std::int16_t, 512> ref_next{};
    spu.PullSamples(ref_next.data(), 256, nullptr);

    auto restored_owner = test_util::MakeOnHeap<Spu>();
    Spu& restored = *restored_owner;
    CHECK(restored.RestoreSnapshot(snap.data(), snap.size()));
    std::array<std::int16_t, 512> rest_next{};
    restored.PullSamples(rest_next.data(), 256, nullptr);
    CHECK(ref_next == rest_next);
}

void TestSpuMusicSfxBusSeparation()
{
    // Music vs SFX bus separation: voice 0 marked as SEQ music scales with MusicVolume, not
    // SfxVolume.
    auto bus_spu_owner = test_util::MakeOnHeap<Spu>();
    Spu& bus_spu = *bus_spu_owner;
    bus_spu.Init();
    const auto tone = MakeAdpcmBlock(0x04U, 0x03U, 0x44U);
    bus_spu.MemWrite(0x1000U, tone.data(), 16U);
    SetupBasicVoice(bus_spu, 0U, 0x1000U, 0x1000U, 0x00FFU, 0x0000U);
    bus_spu.MarkNextKeyOnMusic(0U);
    bus_spu.WriteReg(kRegKeyOnLo, 1U);
    bus_spu.WriteReg(0x0CU, 0x7FFFU);
    bus_spu.SetMusicVolume(0.0F);
    bus_spu.SetSfxVolume(1.0F);
    std::array<std::int16_t, 512> muted_music{};
    bus_spu.PullSamples(muted_music.data(), 256, nullptr);
    CHECK(std::ranges::all_of(muted_music, [](std::int16_t s) { return s == 0; }));
    bus_spu.SetMusicVolume(1.0F);
    bus_spu.SetSfxVolume(0.0F);
    std::array<std::int16_t, 512> audible_music{};
    bus_spu.PullSamples(audible_music.data(), 256, nullptr);
    CHECK(std::ranges::any_of(audible_music, [](std::int16_t s) { return s != 0; }));
}

void FeedXaSineSector(XaDecoder& dec, std::size_t& sample_idx, int& prev1, int& prev2)
{
    constexpr double kInRate = 37800.0;
    constexpr double kFreq = 1000.0;
    constexpr double kAmp = 22000.0;
    constexpr int kRange = 5;
    std::array<std::uint8_t, 2352> raw{};
    raw[18] = 0x44U;
    raw[19] = 0x10U;
    for (std::size_t g = 0U; g < 18U; ++g)
    {
        std::uint8_t* grp = raw.data() + 24U + (g * 128U);
        std::memset(grp, 0x20 | kRange, 16U);
        for (std::size_t b = 0U; b < 4U; ++b)
        {
            for (std::size_t n = 0U; n < 28U; ++n)
            {
                const double ramp = std::min(1.0, static_cast<double>(sample_idx) / 256.0);
                const double phase =
                    2.0 * std::numbers::pi * kFreq * static_cast<double>(sample_idx++) / kInRate;
                const int pred = ((prev1 * 115) + (prev2 * -52) + 32) >> 6;
                const int q = std::clamp(
                    static_cast<int>(std::lround(
                        ((ramp * kAmp * std::sin(phase)) - static_cast<double>(pred)) / 8.0)),
                    -128, 127);
                grp[16U + (n * 4U) + b] = static_cast<std::uint8_t>(static_cast<std::int8_t>(q));
                const int cur = std::clamp(pred + (q * 8), -32768, 32767);
                prev2 = prev1;
                prev1 = cur;
            }
        }
    }
    dec.DecodeSector(raw.data());
}

void TestXaPolyphaseSineSnr()
{
    constexpr double kOutRate = 44100.0;
    constexpr std::size_t kStart = 512U;
    constexpr std::size_t kWindow = 8192U;
    auto dec_owner = test_util::MakeOnHeap<XaDecoder>();
    XaDecoder& dec = *dec_owner;
    dec.Reset();
    dec.SetMute(false);
    dec.SetVolume({kXaUnityVolume, 0, kXaUnityVolume, 0});

    std::size_t sample_idx = 0U;
    int prev1 = 0;
    int prev2 = 0;
    for (int s = 0; s < 6; ++s)
    {
        FeedXaSineSector(dec, sample_idx, prev1, prev2);
    }
    std::vector<std::int16_t> pcm(std::size_t{32768U} * 2U, 0);
    CHECK(dec.PullSamples(pcm.data(), 32768U) > 12000U);

    double sum_cos = 0.0;
    double sum_sin = 0.0;
    double spur_cos = 0.0;
    double spur_sin = 0.0;
    for (std::size_t i = 0U; i < kWindow; ++i)
    {
        const auto y = static_cast<double>(pcm[(kStart + i) * 2U]);
        const double a1 = 2.0 * std::numbers::pi * 1000.0 * static_cast<double>(i) / kOutRate;
        const double a6 = 2.0 * std::numbers::pi * 6300.0 * static_cast<double>(i) / kOutRate;
        sum_cos += y * std::cos(a1);
        sum_sin += y * std::sin(a1);
        spur_cos += y * std::cos(a6);
        spur_sin += y * std::sin(a6);
    }
    const double a = (2.0 / static_cast<double>(kWindow)) * sum_cos;
    const double b = (2.0 / static_cast<double>(kWindow)) * sum_sin;
    double sig_pow = 0.0;
    double err_pow = 0.0;
    for (std::size_t i = 0U; i < kWindow; ++i)
    {
        const double ang = 2.0 * std::numbers::pi * 1000.0 * static_cast<double>(i) / kOutRate;
        const double ideal = (a * std::cos(ang)) + (b * std::sin(ang));
        const double err = static_cast<double>(pcm[(kStart + i) * 2U]) - ideal;
        sig_pow += ideal * ideal;
        err_pow += err * err;
    }
    CHECK(10.0 * std::log10(sig_pow / std::max(err_pow, 1e-12)) > 60.0);
    const double spur_amp = (2.0 / static_cast<double>(kWindow)) * std::hypot(spur_cos, spur_sin);
    CHECK(20.0 * std::log10(std::max(spur_amp, 1e-9) / std::hypot(a, b)) < -65.0);
}

void TestAudioRingResamplerSteadyState()
{
    AudioRingResampler r;
    r.Configure(48000U, 512U);
    std::array<std::int16_t, std::size_t{1024U} * 2U> push_buf{};
    std::array<std::int16_t, std::size_t{1024U} * 2U> pull_buf{};
    r.Push(push_buf.data(), 1024U);

    double prod_rem = 0.0;
    double cons_rem = 0.0;
    double steady_sum = 0.0;
    int steady_n = 0;
    for (int vb = 0; vb < 10000; ++vb)
    {
        prod_rem += 44100.0 * 1001.0 / 60000.0;
        const auto push_n = static_cast<std::uint32_t>(prod_rem);
        prod_rem -= static_cast<double>(push_n);
        r.Push(push_buf.data(), push_n);
        if (vb >= 9000)
        {
            steady_sum += static_cast<double>(r.Stats().ring_fill_ms);
            ++steady_n;
        }
        cons_rem += 48000.0 * 1001.0 / 60000.0;
        const std::uint32_t jitter = ((vb % 3) == 0) ? 360U : 310U;
        while (cons_rem >= 333.0)
        {
            const auto pull_n =
                std::min<std::uint32_t>(jitter, static_cast<std::uint32_t>(cons_rem));
            r.Pull(pull_buf.data(), pull_n, false, 1.0F);
            cons_rem -= static_cast<double>(pull_n);
        }
        if (vb >= 9000)
        {
            steady_sum += static_cast<double>(r.Stats().ring_fill_ms);
            ++steady_n;
        }
    }
    const double avg_fill_ms = steady_sum / static_cast<double>(steady_n);
    const ResamplerStats st = r.Stats();
    CHECK(avg_fill_ms >= 20.0 && avg_fill_ms <= 42.0);
    CHECK(st.total_latency_ms < 45.0F);
    CHECK(st.underruns == 0U);
    CHECK(st.overflows == 0U);
}

void TestAudioRingResamplerFastForward()
{
    AudioRingResampler r;
    r.Configure(48000U, 512U);
    std::array<std::int16_t, std::size_t{1024U} * 2U> push_buf{};
    std::array<std::int16_t, std::size_t{1024U} * 2U> pull_buf{};
    r.Push(push_buf.data(), 1024U);

    for (const unsigned factor : {2U, 4U, 8U})
    {
        for (int frame = 0; frame < 600; ++frame)
        {
            for (unsigned s = 0U; s < factor; ++s)
            {
                r.PushDecimated(push_buf.data(), 736U, factor);
            }
            r.Pull(pull_buf.data(), 800U, false, 1.0F);
        }
        const ResamplerStats ff = r.Stats();
        CHECK(ff.overflows == 0U);
        CHECK(ff.ring_fill_ms < 45.0F);
    }
}

void CheckFastForwardAtDisplayRate(double hz, unsigned speed)
{
    constexpr std::uint32_t kVBlankFrames = 735U;
    constexpr std::uint32_t kWarmupTicks = 240U;
    constexpr std::uint32_t kMeasureTicks = 2400U;
    AudioRingResampler r;
    r.Configure(48000U, 512U);
    std::array<std::int16_t, std::size_t{1024U} * 2U> push_buf{};
    std::array<std::int16_t, std::size_t{1024U} * 2U> pull_buf{};
    r.Push(push_buf.data(), 1024U);
    double vblank_accum = 0.0;
    double pull_accum = 0.0;
    ResamplerStats base{};
    for (std::uint32_t tick = 0U; tick < kWarmupTicks + kMeasureTicks; ++tick)
    {
        vblank_accum += (60.0 * static_cast<double>(speed)) / hz;
        while (vblank_accum >= 1.0)
        {
            vblank_accum -= 1.0;
            r.PushDecimated(push_buf.data(), kVBlankFrames, speed);
        }
        pull_accum += 48000.0 / hz;
        const auto pull_n = static_cast<std::uint32_t>(pull_accum);
        pull_accum -= static_cast<double>(pull_n);
        r.Pull(pull_buf.data(), pull_n, false, 1.0F);
        if (tick + 1U == kWarmupTicks)
        {
            base = r.Stats();
        }
    }
    const ResamplerStats st = r.Stats();
    CHECK(st.underruns == base.underruns);
    CHECK(st.overflows == base.overflows);
    CHECK(st.ring_fill_ms < 45.0F);
}

void TestSpuReverbFirNoQuietBias()
{
    // Verify the 39-tap reverb FIR accumulates before shifting (no negative-tap bias on small DC).
    auto spu_owner = test_util::MakeOnHeap<Spu>();
    Spu& spu = *spu_owner;
    spu.Init();
    // Configure unity pass-through reverb (mLSAME=1, vIIR=0x7FFF, vCOMB1=0x7FFF, vLIN=0x7FFF).
    spu.WriteReg(0x180U, 0x0000U); // MainVolL = 0 (isolate reverb output)
    spu.WriteReg(0x182U, 0x0000U); // MainVolR = 0
    spu.WriteReg(0x184U, 0x7FFFU); // RevVolL = +1.0
    spu.WriteReg(0x186U, 0x7FFFU); // RevVolR = +1.0
    spu.WriteReg(0x1A2U, 0xE000U); // mBASE = 0x70000
    spu.WriteReg(0x1C4U, 0x7FFFU); // vIIR = +1.0
    spu.WriteReg(0x1C6U, 0x7FFFU); // vCOMB1 = +1.0
    spu.WriteReg(0x1D0U, 0x7FFFU); // vAPF1 = +1.0
    spu.WriteReg(0x1D2U, 0x7FFFU); // vAPF2 = +1.0
    spu.WriteReg(0x1D4U, 0x0001U); // mLSAME
    spu.WriteReg(0x1D6U, 0x0002U); // mRSAME
    spu.WriteReg(0x1D8U, 0x0001U); // mLCOMB1
    spu.WriteReg(0x1DAU, 0x0002U); // mRCOMB1
    spu.WriteReg(0x1F4U, 0x0100U); // mLAPF1
    spu.WriteReg(0x1F6U, 0x0200U); // mRAPF1
    spu.WriteReg(0x1F8U, 0x0300U); // mLAPF2
    spu.WriteReg(0x1FAU, 0x0400U); // mRAPF2
    spu.WriteReg(0x1FCU, 0x7FFFU); // vLIN = +1.0
    spu.WriteReg(0x1FEU, 0x7FFFU); // vRIN = +1.0
    spu.WriteReg(0x1AAU, 0xC085U); // SPU on, unmute, reverb master enable, CD enable + CD reverb
    spu.WriteReg(0x1B0U, 0x7FFFU); // CD vol L
    spu.WriteReg(0x1B2U, 0x7FFFU); // CD vol R

    // Feed quiet constant +32 DC into CD input (reverb send); steady-state reverb output must stay
    // near +24..+32 (prior per-tap shifting lost ~10 LSB per FIR pass and inverted tiny signals).
    const auto cd_dc_provider = [](std::int16_t* dst, std::size_t frames) -> std::size_t
    {
        std::fill_n(dst, frames * 2U, std::int16_t{32});
        return frames;
    };
    std::array<std::int16_t, 512> out{};
    spu.PullSamples(out.data(), 256, cd_dc_provider);
    for (std::size_t i = 200U; i < 256U; ++i)
    {
        CHECK(out[i * 2U] >= 24 && out[i * 2U] <= 32);
        CHECK(out[(i * 2U) + 1U] >= 24 && out[(i * 2U) + 1U] <= 32);
    }
}

void TestAudioRingResamplerFastForwardAtDisplayRates()
{
    for (const double hz : {60.0, 120.0, 144.0})
    {
        for (const unsigned speed : {1U, 2U, 4U, 8U})
        {
            CheckFastForwardAtDisplayRate(hz, speed);
        }
    }
}
} // namespace

int RunAudioTest()
{
    TestSpuAdpcmGoldenAndFullBlock();
    TestSpuGaussAndPitchClamp();
    TestSpuAdsrCurve();
    TestSpuNoisePmonSweep();
    TestSpuReverbWrapAndSnapshot();
    TestSpuReverbFirNoQuietBias();
    TestSpuMusicSfxBusSeparation();
    TestXaPolyphaseSineSnr();
    TestAudioRingResamplerSteadyState();
    TestAudioRingResamplerFastForward();
    TestAudioRingResamplerFastForwardAtDisplayRates();
    if (s_failures != 0)
    {
        return 1;
    }
    std::printf("audio unit tests: all passed\n");
    return 0;
}

} // namespace psx::test

int main()
{
    return psx::test::RunAudioTest();
}
