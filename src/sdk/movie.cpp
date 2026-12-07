#include "sdk/movie.h"

#include "disc/disc_source.h"

#include "cd_xa.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

extern "C" {
struct Rect {
    std::int16_t x, y, w, h;
};

struct DispEnv {
    Rect disp, screen;
    std::uint8_t isinter, isrgb24, pad0, pad1;
};

int VSync(int mode);
int ResetGraph(int mode);
void SetDispMask(int mask);
void SetVideoMode(int mode);
DispEnv* SetDefDispEnv(DispEnv* env, int x, int y, int w, int h);
DispEnv* PutDispEnv(DispEnv* env);
int ClearImage(Rect* rect, std::uint8_t r, std::uint8_t g, std::uint8_t b);
int DrawSync(int mode);
int LoadImage(Rect* rect, std::uint32_t* data);
void PadInit(int mode);
unsigned PadRead(int id);
void DecDCTReset(int mode);
void DecDCTin(std::uint32_t* runlevel, int mode);
void DecDCTout(std::uint32_t* buffer, int words);
int DecDCToutSync(int mode);

struct DecDctEnv {
    std::uint8_t iq_y[64];
    std::uint8_t iq_c[64];
    std::int16_t dct[64];
};

DecDctEnv* DecDCTGetEnv(DecDctEnv* env);
DecDctEnv* DecDCTPutEnv(DecDctEnv* env);
int DecDCTvlc(std::uint32_t* bitstream, std::uint32_t* runlevel);
}

namespace {
constexpr std::size_t kUserOffset = 24;
constexpr std::size_t kSubmodeOffset = 18;
constexpr std::size_t kFileOffset = 16;
constexpr std::size_t kChannelOffset = 17;
constexpr std::uint8_t kSubmodeAudio = 0x04;
constexpr std::uint8_t kSubmodeVideo = 0x02;
constexpr std::uint8_t kAudioFile = 1;
constexpr std::uint8_t kAudioChannel = 1;
constexpr std::uint16_t kStreamMagic = 0x160;
constexpr std::size_t kHeaderBytes = 32;
constexpr std::size_t kPayloadBytes = bof3::kSectorSize - kHeaderBytes;
constexpr std::size_t kRunLevelBytes = 0x8000;
constexpr int kScreenWidth = 320;
constexpr int kScreenHeight = 240;
constexpr int kSliceWidth = 24;
constexpr int kRgb24Width = kScreenWidth * 3 / 2;
constexpr int kSliceWords = kSliceWidth * kScreenHeight / 2;
constexpr int kMdecRgb24 = 1;
constexpr int kClearWidth = 960;
constexpr int kClearHeight = 480;
constexpr int kVideoModeNtsc = 0;
constexpr int kVideoModePal = 1;
constexpr unsigned kPadStart = 1U << 11;
constexpr std::uint32_t kLastFrame = 0xDC;
constexpr int kVSyncsPerFrame = 2;
constexpr int kStartVSyncs = 32;
constexpr std::uint8_t kFullVolume = 128;

struct Frame {
    std::uint32_t number = 0;
    std::vector<std::uint8_t> bytes;
};

bool AppendVideoSector(const std::uint8_t* raw, Frame& frame) {
    const std::uint8_t* user = raw + kUserOffset;
    std::uint16_t magic = 0;
    std::uint16_t index = 0;
    std::uint16_t count = 0;
    std::uint32_t number = 0;
    std::memcpy(&magic, user, sizeof(magic));
    std::memcpy(&index, user + 4, sizeof(index));
    std::memcpy(&count, user + 6, sizeof(count));
    std::memcpy(&number, user + 8, sizeof(number));
    if (magic != kStreamMagic) {
        return false;
    }
    if (index == 0) {
        frame.bytes.clear();
        frame.number = number;
    }
    frame.bytes.insert(frame.bytes.end(), user + kHeaderBytes, user + kHeaderBytes + kPayloadBytes);
    return index + 1U == count;
}

class Stream {
public:
    Stream(bof3::DiscSource& disc, bof3::DiscFile file, std::uint32_t sectors)
        : disc_(disc), next_(file.lba), end_(file.lba + sectors) {}

    bool Next(Frame& frame) {
        std::array<std::uint8_t, bof3::kRawSectorSize> raw{};
        while (next_ < end_) {
            const std::uint32_t lba = next_;
            ++next_;
            if (!disc_.ReadSector(lba, raw.data())) {
                return false;
            }
            const std::uint8_t submode = raw[kSubmodeOffset];
            if ((submode & kSubmodeAudio) != 0) {
                if (raw[kFileOffset] == kAudioFile && raw[kChannelOffset] == kAudioChannel) {
                    bof3::cd::XaPlay(raw.data());
                }
                continue;
            }
            if ((submode & kSubmodeVideo) != 0 && AppendVideoSector(raw.data(), frame)) {
                return true;
            }
        }
        return false;
    }

private:
    bof3::DiscSource& disc_;
    std::uint32_t next_;
    std::uint32_t end_;
};

void InitMovieDisplay(std::array<DispEnv, 2>& env, bool is_pal) {
    PadInit(0);
    ResetGraph(0);
    SetDispMask(0);
    SetVideoMode(is_pal ? kVideoModePal : kVideoModeNtsc);
    SetDefDispEnv(env.data(), 0, 0, kScreenWidth, kScreenHeight);
    SetDefDispEnv(&env[1], 0, kScreenHeight, kScreenWidth, kScreenHeight);
    env[0].isrgb24 = 1;
    env[1].isrgb24 = 1;
    Rect clear{0, 0, kClearWidth, kClearHeight};
    ClearImage(&clear, 0, 0, 0);
    DrawSync(0);
    VSync(0);
    PutDispEnv(&env[1]);
    SetDispMask(1);
}

void DecodeFrame(std::uint32_t* runlevel, int y) {
    std::vector<std::uint32_t> slice(kSliceWords);
    DecDCTReset(1);
    DecDctEnv tables;
    DecDCTPutEnv(DecDCTGetEnv(&tables));
    DecDCTin(runlevel, kMdecRgb24);
    for (int x = 0; x < kRgb24Width; x += kSliceWidth) {
        DecDCTout(slice.data(), kSliceWords);
        DecDCToutSync(0);
        Rect rect{static_cast<std::int16_t>(x), static_cast<std::int16_t>(y), kSliceWidth,
                  kScreenHeight};
        LoadImage(&rect, slice.data());
    }
}

}

namespace bof3 {
bool PlayLogoMovie(DiscSource& disc, const LogoMovieSpec& spec) {
    const auto file = disc.Find(spec.path);
    if (!file) {
        const std::string path(spec.path);
        std::fprintf(stderr, "bof3: %s is not on the disc\n", path.c_str());
        return false;
    }
    std::array<DispEnv, 2> env{};
    InitMovieDisplay(env, spec.is_pal);

    for (int v = 0; v < kStartVSyncs; ++v) {
        VSync(0);
    }
    cd::XaReset();
    cd::XaSetVolume({kFullVolume, 0, kFullVolume, 0});
    Stream stream(disc, *file, spec.sectors);
    std::array<std::vector<std::uint32_t>, 2> runlevel;
    runlevel[0].resize(kRunLevelBytes / sizeof(std::uint32_t));
    runlevel[1].resize(kRunLevelBytes / sizeof(std::uint32_t));
    Frame frame;
    std::uint32_t previous = 0;
    std::size_t slot = 0;
    std::size_t page = 0;
    bool primed = false;
    while ((PadRead(0) & kPadStart) == 0 && stream.Next(frame)) {
        const std::uint32_t last = previous;
        previous = frame.number;
        if (primed) {
            DecodeFrame(runlevel[slot].data(), page == 0 ? 0 : kScreenHeight);
        }
        slot ^= 1U;
        std::vector<std::uint8_t> padded = frame.bytes;
        padded.resize(padded.size() + sizeof(std::uint32_t));
        DecDCTvlc(reinterpret_cast<std::uint32_t*>(padded.data()), runlevel[slot].data());
        primed = true;
        for (int v = 0; v < kVSyncsPerFrame; ++v) {
            VSync(0);
        }
        PutDispEnv(&env[page]);
        page ^= 1U;
        if (last >= kLastFrame) {
            break;
        }
    }
    cd::XaReset();
    SetDispMask(0);
    return true;
}

}
