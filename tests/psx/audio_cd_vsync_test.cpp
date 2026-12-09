#include "psx/cd.h"
#include "psx/cd_xa.h"
#include "psx/console.h"
#include "psx/disc.h"
#include "psx/psyq/_backend.h"
#include "psx/psyq/libcd.h"
#include "psx/vsync.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#define CHECK(...) ::psx::test::Check((__VA_ARGS__), #__VA_ARGS__, __FILE__, __LINE__)

namespace
{
int s_last_sync_intr = -1;
std::array<std::uint8_t, 8> s_last_sync_result{};
}

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    int CdPosToInt(CdlLOC* p)
    {
        constexpr int kFramesPerSecond = 75;
        constexpr int kSecondsPerMinute = 60;
        constexpr int kLeadInFrames = 150;
        const auto from_bcd = [](std::uint8_t bcd) -> int
        { return (static_cast<int>(bcd >> 4U) * 10) + static_cast<int>(bcd & 0x0FU); };
        const int minute = from_bcd(p->minute);
        const int second = from_bcd(p->second);
        const int sector = from_bcd(p->sector);
        return (((minute * kSecondsPerMinute) + second) * kFramesPerSecond) + sector -
               kLeadInFrames;
    }

    void PsxBackend_PadsGet([[maybe_unused]] int port, [[maybe_unused]] char* dst,
                            [[maybe_unused]] int len)
    {
    }

    int PsxBackend_InitPad([[maybe_unused]] char* buf_a, [[maybe_unused]] int len_a,
                           [[maybe_unused]] char* buf_b, [[maybe_unused]] int len_b)
    {
        return 0;
    }

    int VSync(int mode);
    int CD_cw(std::uint8_t command, std::uint8_t* param, std::uint8_t* result,
              std::int32_t timeout);
    int CD_sync(int mode, std::uint8_t* result);
    int CD_getsector(void* destination, int words);
    extern CdlCB CD_cbsync;
    extern CdlCB CD_cbready;
}

// NOLINTEND(readability-identifier-naming)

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

constexpr std::size_t kSectorUserOffset = 24;
constexpr std::size_t kSectorCodingOffset = 19;
constexpr std::size_t kGroupBytes = 128;
constexpr std::size_t kHeaderBytes = 16;
constexpr std::size_t kGroupsPerSector = 18;
constexpr std::uint8_t kCodingStereo = 0x01;
constexpr std::uint8_t kCodingHalfRate = 0x04;
constexpr std::uint8_t kCodingEightBit = 0x10;
constexpr std::uint8_t kDefaultUnityAtv = 128;

std::array<std::uint8_t, kRawSectorSize> MakeXaSector(std::uint8_t coding, std::uint8_t header_byte,
                                                      std::uint8_t sample_byte)
{
    std::array<std::uint8_t, kRawSectorSize> sector{};
    sector[18] = 0x44U; // realtime + audio
    sector[kSectorCodingOffset] = coding;
    for (std::size_t g = 0; g < kGroupsPerSector; ++g)
    {
        std::uint8_t* group = sector.data() + kSectorUserOffset + (g * kGroupBytes);
        for (std::size_t h = 0; h < kHeaderBytes; ++h)
        {
            group[h] = header_byte;
        }
        std::memset(group + kHeaderBytes, sample_byte, kGroupBytes - kHeaderBytes);
    }
    return sector;
}

std::vector<std::int16_t> DecodeSingleSector(const std::array<std::uint8_t, kRawSectorSize>& sector)
{
    XaReset();
    XaSetMute(false);
    XaSetVolume({kDefaultUnityAtv, 0, kDefaultUnityAtv, 0});
    XaPlay(sector.data());
    std::vector<std::int16_t> pcm(std::size_t{16384U} * 2U, 0);
    const std::size_t frames = XaPullSamples(pcm.data(), 16384);
    pcm.resize(frames * 2);
    return pcm;
}

void TestXaRangeClampAndEightBit()
{
    // 4-bit: range > 12 must clamp to range 9 per PS1 hardware specification.
    const auto sector_4bit_r15 = MakeXaSector(0x00U, 0x0FU, 0x22U);
    const auto sector_4bit_r9 = MakeXaSector(0x00U, 0x09U, 0x22U);
    const auto pcm_4bit_r15 = DecodeSingleSector(sector_4bit_r15);
    const auto pcm_4bit_r9 = DecodeSingleSector(sector_4bit_r9);
    CHECK(!pcm_4bit_r15.empty());
    CHECK(pcm_4bit_r15 == pcm_4bit_r9);

    // 8-bit mono: range > 8 must clamp to range 9, and non-zero samples produce valid non-zero PCM.
    const auto sector_8bit_r12 = MakeXaSector(kCodingEightBit, 0x0CU, 0x20U);
    const auto sector_8bit_r9 = MakeXaSector(kCodingEightBit, 0x09U, 0x20U);
    const auto pcm_8bit_r12 = DecodeSingleSector(sector_8bit_r12);
    const auto pcm_8bit_r9 = DecodeSingleSector(sector_8bit_r9);
    CHECK(!pcm_8bit_r12.empty());
    CHECK(pcm_8bit_r12 == pcm_8bit_r9);
    CHECK(std::ranges::any_of(pcm_8bit_r12, [](std::int16_t s) { return s != 0; }));

    // 8-bit stereo produces half as many frames per sector as 8-bit mono (plus 64-frame tail
    // decay).
    const auto sector_8bit_stereo = MakeXaSector(kCodingEightBit | kCodingStereo, 0x04U, 0x10U);
    const auto pcm_8bit_stereo = DecodeSingleSector(sector_8bit_stereo);
    CHECK(!pcm_8bit_stereo.empty());
    CHECK(pcm_8bit_stereo.size() * 2 <= pcm_8bit_r9.size() + 256);
}

void TestXaHalfRateResampler()
{
    // 18.9 kHz 4-bit stereo (half rate) upsamples 2x via 29-tap half-band FIR then 6:7 polyphase.
    // Feed constant DC samples (filter 0, range 6 -> sample value = (2 << 8) >> 6 = +8... use +4 ->
    // (4 << 12) >> 4 = +1024 in 4-bit) across several sectors and check steady-state DC unity gain.
    const auto dc_sector = MakeXaSector(kCodingStereo | kCodingHalfRate, 0x04U, 0x44U);
    XaReset();
    XaSetMute(false);
    XaSetVolume({kDefaultUnityAtv, 0, kDefaultUnityAtv, 0});
    for (int i = 0; i < 4; ++i)
    {
        XaPlay(dc_sector.data());
    }
    std::vector<std::int16_t> pcm(std::size_t{65536U} * 2U, 0);
    const std::size_t frames = XaPullSamples(pcm.data(), 65536);
    // 4 sectors * 18 groups * 4 blocks * 28 samples = 8064 frames at 18.9 kHz -> ~18816 at 44.1 kHz
    CHECK(frames > 18000 && frames < 19200);
    // Sample well past filter startup transient: DC gain of both filters must be unity (~1024).
    const std::size_t probe = (frames / 2) * 2;
    CHECK(std::abs(static_cast<int>(pcm[probe]) - 1024) <= 2);
    CHECK(std::abs(static_cast<int>(pcm[probe + 1]) - 1024) <= 2);
}

class CFakeDiscSource final : public IDiscSource
{
public:
    explicit CFakeDiscSource(std::size_t sector_count) : m_sectors(sector_count)
    {
        for (std::size_t lba = 0; lba < sector_count; ++lba)
        {
            auto& raw = m_sectors[lba];
            raw[12] = 0x00U;
            raw[13] = 0x02U;
            raw[14] = static_cast<std::uint8_t>(lba & 0xFFU);
            raw[15] = 0x02U; // Mode 2
            raw[16] = 0x05U; // file
            raw[17] = 0x03U; // channel
            raw[18] = 0x64U; // submode
            raw[19] = 0x05U; // coding
        }
    }

    std::optional<DiscFile> Find([[maybe_unused]] std::string_view path) override
    {
        return std::nullopt;
    }

    bool ReadSector(std::uint32_t lba, std::uint8_t* out) override
    {
        if (lba >= m_sectors.size())
        {
            return false;
        }
        std::memcpy(out, m_sectors[lba].data(), kRawSectorSize);
        return true;
    }

    [[nodiscard]] std::string Describe() const override { return "memory"; }

private:
    std::vector<std::array<std::uint8_t, kRawSectorSize>> m_sectors;
};

void OnSyncCallback(unsigned char intr, unsigned char* result)
{
    s_last_sync_intr = static_cast<int>(intr);
    if (result != nullptr)
    {
        std::memcpy(s_last_sync_result.data(), result, s_last_sync_result.size());
    }
}

void TestCdSeekGetlocLAndFlush()
{
    CFakeDiscSource disc(16);
    AttachDisc(disc);
    CD_cbsync = OnSyncCallback;
    s_last_sync_intr = -1;

    // SetLoc to LBA 7 (00:02:07 BCD) then SeekL.
    CdlLOC loc = {0x00U, 0x02U, 0x07U, 0x00U};
    CHECK(CD_cw(0x02U, reinterpret_cast<std::uint8_t*>(&loc), nullptr, 0) == 0);
    CHECK(CD_cw(0x15U, nullptr, nullptr, 0) == 0); // CdlSeekL

    // CdlGetlocL with result == nullptr (as CdControlF(CdlGetlocL, 0) uses) must still populate
    // all 8 bytes from real sector raw[12..19] and deliver them to CD_cbsync and CD_sync.
    s_last_sync_result.fill(0);
    CHECK(CD_cw(0x10U, nullptr, nullptr, 0) == 0);
    CHECK(s_last_sync_intr == 2); // CdlComplete
    CHECK(s_last_sync_result[0] == 0x00U && s_last_sync_result[1] == 0x02U &&
          s_last_sync_result[2] == 0x07U && s_last_sync_result[3] == 0x02U &&
          s_last_sync_result[4] == 0x05U && s_last_sync_result[5] == 0x03U &&
          s_last_sync_result[6] == 0x64U && s_last_sync_result[7] == 0x05U);

    std::array<std::uint8_t, 8> sync_copy{};
    CHECK(CD_sync(0, sync_copy.data()) == 2);
    CHECK(sync_copy == s_last_sync_result);

    // Queue XA samples, then issue CdlStop and verify XA queue flushes.
    const auto sector = MakeXaSector(0x00U, 0x04U, 0x22U);
    XaPlay(sector.data());
    CHECK(CD_cw(0x08U, nullptr, nullptr, 0) == 0); // CdlStop
    std::array<std::int16_t, 64> drain{};
    CHECK(XaPullSamples(drain.data(), 32) == 0);

    // CdlPause also flushes XA queue.
    XaPlay(sector.data());
    CHECK(CD_cw(0x09U, nullptr, nullptr, 0) == 0); // CdlPause
    CHECK(XaPullSamples(drain.data(), 32) == 0);
    CD_cbsync = nullptr;
}

std::uint32_t s_fast_ready_calls = 0U;
std::uint32_t s_fast_consume_limit = 0U;
bool s_fast_header_only = false;

void OnFastReadyConsume([[maybe_unused]] unsigned char intr, [[maybe_unused]] unsigned char* result)
{
    ++s_fast_ready_calls;
    if (s_fast_ready_calls <= s_fast_consume_limit)
    {
        std::array<std::uint32_t, 3> hdr{};
        (void)CD_getsector(hdr.data(), 3);
        if (!s_fast_header_only)
        {
            std::array<std::uint32_t, 512> user{};
            (void)CD_getsector(user.data(), 512);
        }
    }
}

void BeginDoubleSpeedRead(CFakeDiscSource& disc)
{
    AttachDisc(disc);
    ResetVSyncState();
    CD_cbready = OnFastReadyConsume;
    std::uint8_t mode = 0x80U; // double-speed, non-realtime
    CHECK(CD_cw(0x0EU, &mode, nullptr, 0) == 0);
    CdlLOC loc = {0x00U, 0x02U, 0x00U, 0x00U};
    CHECK(CD_cw(0x02U, reinterpret_cast<std::uint8_t*>(&loc), nullptr, 0) == 0);
    CHECK(CD_cw(0x06U, nullptr, nullptr, 0) == 0); // CdlReadN
}

void TestVanillaDefaultCdRate()
{
    CFakeDiscSource disc(64);
    BeginDoubleSpeedRead(disc);
    CHECK(!IsFastCdLoadEnabled());

    // First VBlank pays INT3 + read-start lock-on (~0.44 VBlanks), then sustains 2x rate
    // (150 sectors/sec ~= 2.51 sectors/VBlank).
    s_fast_ready_calls = 0U;
    s_fast_consume_limit = 100U;
    DeliverCdSectors();
    CHECK(s_fast_ready_calls == 1U);
    DeliverCdSectors();
    CHECK(s_fast_ready_calls == 3U);
    for (int v = 0; v < 8; ++v)
    {
        DeliverCdSectors();
    }
    // Across 10 VBlanks at 2x (minus ~0.44 startup), expect 23 sectors delivered.
    CHECK(s_fast_ready_calls == 23U);

    CHECK(CD_cw(0x09U, nullptr, nullptr, 0) == 0); // CdlPause (2-response)
    CHECK(CD_sync(1, nullptr) == 0); // CdlNoIntr while pausing
    while (CD_sync(1, nullptr) == 0)
    {
        DeliverCdSectors();
    }
    CHECK(CD_sync(1, nullptr) == 2); // CdlComplete
    CD_cbready = nullptr;
}

void TestVanillaSingleSpeedCdRate()
{
    CFakeDiscSource disc(64);
    AttachDisc(disc);
    ResetVSyncState();
    CD_cbready = OnFastReadyConsume;
    std::uint8_t mode_1x = 0x00U;
    CHECK(CD_cw(0x0EU, &mode_1x, nullptr, 0) == 0);
    CdlLOC loc = {0x00U, 0x02U, 0x00U, 0x00U};
    CHECK(CD_cw(0x02U, reinterpret_cast<std::uint8_t*>(&loc), nullptr, 0) == 0);
    CHECK(CD_cw(0x06U, nullptr, nullptr, 0) == 0);
    s_fast_ready_calls = 0U;
    s_fast_consume_limit = 100U;
    for (int v = 0; v < 20 && s_fast_ready_calls == 0U; ++v)
    {
        DeliverCdSectors();
    }
    const std::uint32_t after_first = s_fast_ready_calls;
    CHECK(after_first > 0U);
    for (int v = 0; v < 10; ++v)
    {
        DeliverCdSectors();
    }
    const std::uint32_t delivered_1x = s_fast_ready_calls - after_first;
    CHECK(delivered_1x >= 12U && delivered_1x <= 13U);

    CHECK(CD_cw(0x08U, nullptr, nullptr, 0) == 0); // CdlStop
    CHECK(CD_sync(0, nullptr) == 2);
    CD_cbready = nullptr;
}

void TestCdSeekSpinUpAndAsyncRead()
{
    // Seek latency scales monotonically with LBA distance.
    const std::uint64_t zero_seek = CdDrive::SeekCycles(1000U, 1000U);
    const std::uint64_t near_seek = CdDrive::SeekCycles(1000U, 2000U);
    const std::uint64_t far_seek = CdDrive::SeekCycles(1000U, 200000U);
    CHECK(zero_seek < near_seek && near_seek < far_seek);

    CFakeDiscSource disc(32);
    AttachDisc(disc);
    ResetVSyncState();
    SetFastCdLoad(false);

    // Stopping the motor makes the next Seek/Standby pay spin-up latency (> 50 VBlanks).
    CHECK(CD_cw(0x08U, nullptr, nullptr, 0) == 0); // CdlStop
    CHECK(CD_sync(0, nullptr) == 2);
    CHECK(!ActiveConsole()->cd.MotorRunning());
    CHECK(CD_cw(0x07U, nullptr, nullptr, 0) == 0); // CdlStandby
    int spinup_vblanks = 0;
    while (CD_sync(1, nullptr) == 0 && spinup_vblanks < 120)
    {
        DeliverCdSectors();
        ++spinup_vblanks;
    }
    CHECK(spinup_vblanks >= 55 && spinup_vblanks <= 65);
    CHECK(ActiveConsole()->cd.MotorRunning());

    // Async CdRead delivers sectors across VBlanks and decrements CdReadSync(1) to 0.
    CdlLOC loc = {0x00U, 0x02U, 0x00U, 0x00U};
    CHECK(CD_cw(0x02U, reinterpret_cast<std::uint8_t*>(&loc), nullptr, 0) == 0);
    std::vector<std::uint32_t> buf(std::size_t{10U} * std::size_t{512U}, 0U);
    CHECK(CdRead(10, buf.data(), 0x80) == 1);
    CHECK(CdReadSync(1, nullptr) == 10);
    int read_vblanks = 0;
    while (CdReadSync(1, nullptr) > 0 && read_vblanks < 30)
    {
        DeliverCdSectors();
        ++read_vblanks;
    }
    CHECK(CdReadSync(1, nullptr) == 0);
    CHECK(read_vblanks >= 4 && read_vblanks <= 15);
}

void TestFastCdBurstCapAndBackpressure()
{
    CFakeDiscSource disc(64);
    BeginDoubleSpeedRead(disc);
    SetFastCdLoad(true);
    CHECK(IsFastCdLoadEnabled());

    // Opt-in fast CD load: burst must stay strictly below BOF3's 23-slot EMI ring (22).
    s_fast_ready_calls = 0U;
    s_fast_consume_limit = 100U;
    DeliverCdSectors();
    CHECK(s_fast_ready_calls == CdDrive::kFastLoadSectorsPerFrame);

    // Intermediate VBlank of VSync(2): must not deliver fast sectors until PendingVBlanks() <= 1.
    ActiveConsole()->events.SetPendingVBlanks(2);
    s_fast_ready_calls = 0U;
    s_fast_consume_limit = 100U;
    DeliverCdSectors();
    CHECK(s_fast_ready_calls == 0U);
    ConsumeOneVBlank();
    DeliverCdSectors();
    CHECK(s_fast_ready_calls == CdDrive::kFastLoadSectorsPerFrame);
    ConsumeOneVBlank();

    // Backpressure: if callback does not consume sector 5, burst stops immediately on sector 5.
    s_fast_ready_calls = 0U;
    s_fast_consume_limit = 4U;
    s_fast_header_only = false;
    DeliverCdSectors();
    CHECK(s_fast_ready_calls == 5U);

    // Header-only consumer (native code overlay skipping payload copy): must still advance LBA.
    CdlLOC loc = {0x00U, 0x02U, 0x00U, 0x00U};
    CHECK(CD_cw(0x02U, reinterpret_cast<std::uint8_t*>(&loc), nullptr, 0) == 0);
    CHECK(CD_cw(0x06U, nullptr, nullptr, 0) == 0); // CdlReadN
    s_fast_ready_calls = 0U;
    s_fast_consume_limit = 100U;
    s_fast_header_only = true;
    DeliverCdSectors();
    CHECK(s_fast_ready_calls == CdDrive::kFastLoadSectorsPerFrame);
    s_fast_header_only = false;

    CHECK(CD_cw(0x08U, nullptr, nullptr, 0) == 0); // CdlStop
    ActiveConsole()->cd.Reset();
    CHECK(IsFastCdLoadEnabled());
    SetFastCdLoad(false);
    CHECK(!IsFastCdLoadEnabled());
    CD_cbready = nullptr;
}

void TestDeterministicVSync()
{
    ResetVSyncState();
    CHECK(VSync(-1) == 0);
    const int first_hblank = VSync(1);
    const int second_hblank = VSync(1);
    CHECK(first_hblank > 0 && first_hblank < 0xF1);
    CHECK(second_hblank > first_hblank && second_hblank < 0xF1);
    for (int i = 0; i < 32; ++i)
    {
        CHECK(VSync(1) < 0xF1);
    }

    ConsumeOneVBlank();
    CHECK(VSync(-1) == 1);
    // HBlank counter resets deterministically on the new VBlank.
    CHECK(VSync(1) == first_hblank);

    ConsumeOneVBlank();
    CHECK(VSync(-1) == 2);
}

} // namespace

int RunAudioCdVsyncTest()
{
    TestXaRangeClampAndEightBit();
    TestXaHalfRateResampler();
    TestCdSeekGetlocLAndFlush();
    TestVanillaDefaultCdRate();
    TestVanillaSingleSpeedCdRate();
    TestCdSeekSpinUpAndAsyncRead();
    TestFastCdBurstCapAndBackpressure();
    TestDeterministicVSync();
    if (s_failures != 0)
    {
        return 1;
    }
    std::printf("audio/cd/vsync tests: all passed\n");
    return 0;
}

} // namespace psx::test

int main()
{
    return psx::test::RunAudioCdVsyncTest();
}
