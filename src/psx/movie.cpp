#include "psx/movie.h"

#include "psx/audio.h"
#include "psx/disc.h"
#include "psx/psyq/_abi.h"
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
constexpr int kFullVolume = 128;
constexpr int kFadeStep = 8;
constexpr std::uint32_t kFadeOutLeadFrames = 16U;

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
        : m_disc(disc), m_next(file.lba), m_end(file.lba + spec.sectors),
          m_audio_file(spec.audio_file), m_audio_channel(spec.audio_channel)
    {
    }

    void Prebuffer()
    {
        while (m_count < kQueueFrames)
        {
            const std::size_t slot = (m_head + m_count) % kQueueFrames;
            if (!ReadOneFrame(m_queue[slot]))
            {
                break;
            }
            ++m_count;
        }
    }

    bool Next(FrameBuffer& frame)
    {
        Prebuffer();
        if (m_count == 0U)
        {
            return false;
        }
        frame = m_queue[m_head];
        m_head = (m_head + 1U) % kQueueFrames;
        --m_count;
        Prebuffer();
        return true;
    }

private:
    bool ReadOneFrame(FrameBuffer& frame)
    {
        std::array<std::uint8_t, psx::kRawSectorSize> scratch{};
        while (m_next < m_end)
        {
            const std::uint32_t lba = m_next++;
            const std::span<const std::uint8_t> raw = m_disc.SectorView(lba, scratch);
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
    std::uint32_t m_next;
    std::uint32_t m_end;
    std::uint8_t m_audio_file;
    std::uint8_t m_audio_channel;
    std::array<FrameBuffer, kQueueFrames> m_queue{};
    std::size_t m_head = 0U;
    std::size_t m_count = 0U;
};

void WaitVSyncs(int count)
{
    for (int v = 0; v < count; ++v)
    {
        VSync(0);
    }
}

void UpdateAudioFade(int& volume, std::uint32_t frame_num, std::uint32_t last_frame,
                     bool fading_out)
{
    const bool near_end = fading_out || (last_frame > kFadeOutLeadFrames &&
                                         frame_num + kFadeOutLeadFrames >= last_frame);
    if (near_end)
    {
        volume = std::max(0, volume - kFadeStep);
    }
    else if (volume < kFullVolume)
    {
        volume = std::min(kFullVolume, volume + kFadeStep);
    }
    const auto v = static_cast<std::uint8_t>(volume);
    psx::XaSetVolume({v, 0, v, 0});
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

    bool DecodeAndPresent(FrameBuffer& frame, std::uint32_t last_frame, int& volume)
    {
        std::memset(frame.bytes.data() + frame.size, 0, kFramePadBytes);
        DecDCTvlc(reinterpret_cast<psyq_ulong_t*>(frame.bytes.data()),
                  reinterpret_cast<psyq_ulong_t*>(runlevel[slot].data()));
        DecodeCurrentSlot(page == 0U ? 0 : kScreenHeight);
        UpdateAudioFade(volume, frame.number, last_frame, false);
        WaitVSyncs(kVSyncsPerFrame);
        PutDispEnv(&env[page]);
        page ^= 1U;
        slot ^= 1U;
        return frame.number < last_frame;
    }
};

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

    auto decoder = std::make_unique<MovieDecoder>();
    decoder->Init(spec.is_pal);
    XaReset();
    FlushSpuCdRing();
    int volume = 0;
    XaSetVolume({0, 0, 0, 0});

    constexpr std::uint32_t kMinSkipFrames = 15U;
    constexpr std::uint32_t kSkipButtons = PADstart | PADRdown;
    auto stream = std::make_unique<Stream>(disc, *file, spec);
    auto frame = std::make_unique<FrameBuffer>();
    std::uint32_t decoded_frames = 0U;
    while (stream->Next(*frame))
    {
        if (decoded_frames >= kMinSkipFrames && (PadRead(0) & kSkipButtons) != 0U)
        {
            break;
        }
        ++decoded_frames;
        if (!decoder->DecodeAndPresent(*frame, spec.last_frame, volume))
        {
            break;
        }
    }
    while (volume > 0)
    {
        UpdateAudioFade(volume, spec.last_frame, spec.last_frame, true);
        WaitVSyncs(1);
    }
    XaReset();
    FlushSpuCdRing();
    SetDispMask(0);
    decoder->env[0].isrgb24 = 0;
    PutDispEnv(decoder->env.data());
    return true;
}

}
