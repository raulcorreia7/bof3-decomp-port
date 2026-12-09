#include "psx/movie.h"

#include "psx/audio.h"
#include "psx/cd.h"
#include "psx/console.h"
#include "psx/disc.h"
#include "psx/psyq/_abi.h"
#include "psx/psyq/libcd.h"
#include "psx/psyq/libetc.h"
#include "psx/psyq/libgpu.h"
#include "psx/psyq/libpress.h"

#include "cd_xa.h"
#include "core/endian.h"
#include "core/log.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <span>
#include <string_view>
#include <vector>

namespace
{
constexpr std::size_t kUserOffset = 24;
constexpr std::size_t kSubmodeOffset = 18;
constexpr std::size_t kFileOffset = 16;
constexpr std::size_t kChannelOffset = 17;
constexpr std::size_t kIndexOffset = 4;
constexpr std::size_t kCountOffset = 6;
constexpr std::size_t kNumberOffset = 8;
constexpr std::uint8_t kSubmodeAudio = 0x04;
constexpr std::uint8_t kSubmodeVideo = 0x02;
constexpr std::uint16_t kStreamMagic = 0x160;
constexpr std::size_t kHeaderBytes = 32;
constexpr std::size_t kPayloadBytes = psx::kSectorSize - kHeaderBytes;
constexpr std::size_t kMaxFrameBytes = 32768U;
constexpr std::size_t kFramePadBytes = 4U;
constexpr std::size_t kRunLevelWords = 0x8000U / sizeof(std::uint32_t);
constexpr int kScreenWidth = 320;
constexpr int kScreenHeight = 240;
constexpr int kSliceWidth = 24;
constexpr int kRgb24Width = kScreenWidth * 3 / 2;
constexpr std::size_t kSliceWords = static_cast<std::size_t>(kSliceWidth * kScreenHeight / 2);
constexpr int kMdecRgb24 = 1;
constexpr int kClearWidth = 960;
constexpr int kClearHeight = 480;
constexpr int kVSyncsPerFrame = 2;
constexpr std::uint8_t kFullVolume = 128;
constexpr int kExeReadMode = 0x80; // CdlModeSpeed (2x), matches sys_load_exe.c
constexpr std::size_t kSectorWords = psx::kSectorSize / sizeof(std::uint32_t);

struct FrameBuffer
{
    std::uint32_t number = 0;
    std::size_t size = 0;
    std::array<std::uint8_t, kMaxFrameBytes + kFramePadBytes> bytes{};
};

bool AppendVideoSector(const std::uint8_t* raw, FrameBuffer& frame)
{
    const std::uint8_t* user = raw + kUserOffset;
    const std::uint16_t magic = core::ReadLe16(user);
    const std::uint16_t index = core::ReadLe16(user + kIndexOffset);
    const std::uint16_t count = core::ReadLe16(user + kCountOffset);
    const std::uint32_t number = core::ReadLe32(user + kNumberOffset);
    if (magic != kStreamMagic)
    {
        return false;
    }
    if (index == 0U)
    {
        frame.size = 0U;
        frame.number = number;
    }
    const std::size_t space = kMaxFrameBytes - frame.size;
    const std::size_t copy_bytes = std::min(kPayloadBytes, space);
    if (copy_bytes > 0U)
    {
        std::memcpy(frame.bytes.data() + frame.size, user + kHeaderBytes, copy_bytes);
        frame.size += copy_bytes;
    }
    return index + 1U == count;
}

class Stream
{
public:
    static constexpr std::size_t kQueueFrames = 2U;

    Stream(psx::IDiscSource& disc, psx::DiscFile file, const psx::LogoMovieSpec& spec)
        : m_disc(disc), m_start(file.lba), m_next(file.lba), m_end(file.lba + spec.sectors),
          m_audio_file(spec.audio_file), m_audio_channel(spec.audio_channel)
    {
    }

    void Prebuffer()
    {
        while (m_count < kQueueFrames)
        {
            const std::size_t slot = (m_head + m_count) % kQueueFrames;
            if (!m_queue[slot])
            {
                m_queue[slot] = std::make_unique<FrameBuffer>();
            }
            if (!ReadOneFrame(*m_queue[slot]))
            {
                break;
            }
            ++m_count;
        }
    }

    bool Next(std::unique_ptr<FrameBuffer>& frame)
    {
        Prebuffer();
        if (m_count == 0U)
        {
            return false;
        }
        std::swap(frame, m_queue[m_head]);
        m_head = (m_head + 1U) % kQueueFrames;
        --m_count;
        Prebuffer();
        return true;
    }

    [[nodiscard]] std::uint32_t CurrentLba() const noexcept { return m_next; }

    [[nodiscard]] std::uint32_t SectorsConsumed() const noexcept { return m_next - m_start; }

    bool ReadInitialFrame(FrameBuffer& frame) { return ReadOneFrame(frame); }

private:
    bool ReadOneFrame(FrameBuffer& frame)
    {
        while (m_next < m_end)
        {
            const std::uint32_t lba = m_next++;
            const std::span<const std::uint8_t> raw = m_disc.SectorView(lba, m_raw_scratch);
            if (raw.empty())
            {
                return false;
            }
            const std::uint8_t submode = raw[kSubmodeOffset];
            if ((submode & kSubmodeAudio) != 0U)
            {
                if (raw[kFileOffset] == m_audio_file && raw[kChannelOffset] == m_audio_channel)
                {
                    psx::XaPlay(raw.data());
                }
                continue;
            }
            if ((submode & kSubmodeVideo) != 0U && AppendVideoSector(raw.data(), frame))
            {
                return true;
            }
        }
        return false;
    }

    psx::IDiscSource& m_disc;
    std::uint32_t m_start;
    std::uint32_t m_next;
    std::uint32_t m_end;
    std::uint8_t m_audio_file;
    std::uint8_t m_audio_channel;
    std::array<std::unique_ptr<FrameBuffer>, kQueueFrames> m_queue{};
    std::array<std::uint8_t, psx::kRawSectorSize> m_raw_scratch{};
    std::size_t m_head = 0U;
    std::size_t m_count = 0U;
};

void WaitCyclesAsVSyncs(std::uint64_t cycles, bool is_pal)
{
    const std::uint64_t per_vblank = psx::CdDrive::CyclesPerVBlank(is_pal);
    const std::uint64_t vblanks = (cycles + per_vblank - 1U) / per_vblank;
    for (std::uint64_t v = 0; v < vblanks; ++v)
    {
        VSync(0);
    }
}

void PaceLogoExeLoad(psx::IDiscSource& disc, std::string_view exe_path)
{
    if (exe_path.empty() || psx::IsFastCdLoadEnabled())
    {
        return;
    }
    const auto exe = disc.Find(exe_path);
    if (!exe || exe->size == 0U)
    {
        return;
    }
    const auto total_sectors =
        static_cast<int>((exe->size + psx::kSectorSize - 1U) / psx::kSectorSize);
    const int body_sectors = std::max(total_sectors - 1, 0);
    std::vector<std::uint32_t> scratch(
        static_cast<std::size_t>(std::max(body_sectors, 1)) * kSectorWords, 0U);

    // Matches retail SYS_LoadExe: read 1 header sector, then body sectors at 2x via CdRead.
    CdlLOC loc{};
    CdIntToPos(static_cast<int>(exe->lba), &loc);
    CdControl(CdlSetloc, reinterpret_cast<std::uint8_t*>(&loc), nullptr);
    CdRead(1, scratch.data(), kExeReadMode);
    while (CdReadSync(1, nullptr) > 0)
    {
        VSync(0);
    }
    if (body_sectors > 0)
    {
        CdIntToPos(static_cast<int>(exe->lba + 1U), &loc);
        CdControlB(CdlSetloc, reinterpret_cast<std::uint8_t*>(&loc), nullptr);
        CdRead(body_sectors, scratch.data(), kExeReadMode);
        while (CdReadSync(1, nullptr) > 0)
        {
            VSync(0);
        }
    }
    CdInit();
}

void InitMovieDisplay(std::array<DISPENV, 2>& env, bool is_pal)
{
    PadInit(0);
    ResetGraph(0);
    SetDispMask(0);
    SetVideoMode(is_pal ? MODE_PAL : MODE_NTSC);
    SetDefDispEnv(env.data(), 0, 0, kScreenWidth, kScreenHeight);
    SetDefDispEnv(&env[1], 0, kScreenHeight, kScreenWidth, kScreenHeight);
    env[0].isrgb24 = 1;
    env[1].isrgb24 = 1;
    RECT clear{0, 0, kClearWidth, kClearHeight};
    ClearImage(&clear, 0, 0, 0);
    DrawSync(0);
    VSync(0);
    PutDispEnv(&env[1]);
    SetDispMask(1);
}

struct MovieDecoder
{
    std::array<DISPENV, 2> env{};
    std::array<std::array<std::uint32_t, kRunLevelWords>, 2> runlevel{};
    std::array<std::uint32_t, kSliceWords> slice{};
    std::size_t slot = 0;
    std::size_t page = 0;

    void Init(bool is_pal)
    {
        InitMovieDisplay(env, is_pal);
        DecDCTReset(0);
        DECDCTENV tables{};
        DecDCTPutEnv(DecDCTGetEnv(&tables));
    }

    void DecodeCurrentSlot(int y)
    {
        DecDCTReset(1);
        DecDCTin(reinterpret_cast<psyq_ulong_t*>(runlevel[slot].data()), kMdecRgb24);
        for (int x = 0; x < kRgb24Width; x += kSliceWidth)
        {
            DecDCTout(reinterpret_cast<psyq_ulong_t*>(slice.data()), static_cast<int>(kSliceWords));
            DecDCToutSync(0);
            RECT rect{static_cast<std::int16_t>(x), static_cast<std::int16_t>(y), kSliceWidth,
                      kScreenHeight};
            LoadImage(&rect, slice.data());
        }
        DrawSync(0);
    }

    bool DecodeAndPresent(FrameBuffer& frame, std::uint32_t last_frame)
    {
        std::memset(frame.bytes.data() + frame.size, 0, kFramePadBytes);
        DecDCTvlc(reinterpret_cast<psyq_ulong_t*>(frame.bytes.data()),
                  reinterpret_cast<psyq_ulong_t*>(runlevel[slot].data()));
        DecodeCurrentSlot(page == 0U ? 0 : kScreenHeight);
        VSync(kVSyncsPerFrame);
        PutDispEnv(&env[page]);
        page ^= 1U;
        slot ^= 1U;
        return frame.number < last_frame;
    }
};

void PaceStreamStart(const Stream& stream, std::uint32_t file_lba, bool is_pal)
{
    if (!psx::IsFastCdLoadEnabled())
    {
        const std::uint32_t head = psx::ActiveConsole()->cd.HeadLba();
        const std::uint64_t seek_cycles =
            head != file_lba ? psx::CdDrive::SeekCycles(head, file_lba) : 0ULL;
        const std::uint64_t prebuffer_cycles =
            seek_cycles + psx::CdDrive::ReadStartOverheadCycles() +
            (static_cast<std::uint64_t>(stream.SectorsConsumed()) *
             psx::CdDrive::SectorCycles(true));
        WaitCyclesAsVSyncs(prebuffer_cycles, is_pal);
    }
    psx::ActiveConsole()->cd.SetHeadLba(stream.CurrentLba());
}

}

namespace psx
{
bool PlayLogoMovie(IDiscSource& disc, const LogoMovieSpec& spec)
{
    const auto file = disc.Find(spec.path);
    if (!file)
    {
        core::Log::Error("disc", "\"{}\" is not on the disc", spec.path);
        return false;
    }

    PaceLogoExeLoad(disc, spec.exe_path);

    auto decoder = std::make_unique<MovieDecoder>();
    decoder->Init(spec.is_pal);
    XaReset();
    FlushSpuCdRing();
    XaSetVolume({0, 0, 0, 0});

    constexpr std::uint32_t kSkipButtons = PADstart | PADRdown;
    auto stream = std::make_unique<Stream>(disc, *file, spec);
    auto frame = std::make_unique<FrameBuffer>();
    bool have_frame = stream->ReadInitialFrame(*frame);
    if (have_frame)
    {
        PaceStreamStart(*stream, file->lba, spec.is_pal);
    }
    XaSetVolume({kFullVolume, 0, kFullVolume, 0});

    while (have_frame && (PadRead(0) & kSkipButtons) == 0U)
    {
        const bool keep_going = decoder->DecodeAndPresent(*frame, spec.last_frame);
        ActiveConsole()->cd.SetHeadLba(stream->CurrentLba());
        have_frame = keep_going && stream->Next(frame);
    }
    XaSetVolume({0, 0, 0, 0});
    XaReset();
    FlushSpuCdRing();
    if (!IsFastCdLoadEnabled())
    {
        WaitCyclesAsVSyncs(CdDrive::PauseCycles(true), spec.is_pal);
    }
    SetDispMask(0);
    decoder->env[0].isrgb24 = 0;
    PutDispEnv(decoder->env.data());
    return true;
}

}
