#include "psx/audio.h"

#include "psx/backend.h"
#include "psx/cd_xa.h"
#include "psx/console.h"
#include "psx/spu.h"

#include "core/memory.h"
#include "core/profile.h"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <libspu.h>
#include <span>
#include <vector>

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    long GetVideoMode(void);
    void PsxBackend_SpuSetVoiceAttr(SpuVoiceAttr* arg);
    void PsxBackend_SpuGetVoiceAttr(SpuVoiceAttr* arg);
    void PsxBackend_SpuSetCommonAttr(SpuCommonAttr* attr);
    long PsxBackend_SpuSetReverbModeParam(SpuReverbAttr* attr);
    void PsxBackend_SpuGetReverbModeParam(SpuReverbAttr* attr);
    long PsxBackend_SpuSetReverbDepth(SpuReverbAttr* attr);
}

// NOLINTEND(readability-identifier-naming)

namespace
{
constexpr std::size_t kChannels = 2U;
constexpr std::uint64_t kSampleRate = psx::kSpuSampleRate;
// PS1 hardware progressive GPU timing (PSX-SPX "GPU Timings"):
// NTSC: 53,693,175 Hz / (263 lines * 3413 video cycles) = 59.81733 Hz (~737.24 frames/VBlank).
// PAL:  53,203,425 Hz / (314 lines * 3406 video cycles) = 49.74603 Hz (~886.50 frames/VBlank).
constexpr std::uint64_t kNtscRateNum = 53'693'175ULL;
constexpr std::uint64_t kNtscRateDen = 263ULL * 3413ULL;
constexpr std::uint64_t kPalRateNum = 53'203'425ULL;
constexpr std::uint64_t kPalRateDen = 314ULL * 3406ULL;

struct AudioState
{
    psx::SndSnapshotSizeFn snd_snap_size = nullptr;
    psx::SndCaptureSnapshotFn snd_snap_capture = nullptr;
    psx::SndRestoreSnapshotFn snd_snap_restore = nullptr;
    std::uint64_t rate_remainder = 0;
};

AudioState s_audio;

int FramesForOneVBlank()
{
    const bool pal = GetVideoMode() != 0;
    const std::uint64_t rate_num = pal ? kPalRateNum : kNtscRateNum;
    const std::uint64_t rate_den = pal ? kPalRateDen : kNtscRateDen;
    const std::uint64_t total = (kSampleRate * rate_den) + s_audio.rate_remainder;
    const std::uint64_t frames = total / rate_num;
    s_audio.rate_remainder = total % rate_num;
    return static_cast<int>(frames);
}

} // namespace

namespace psx
{

void InitSpu()
{
    ActiveConsole()->events.SetVideoModeSource(
        []() -> std::int32_t { return static_cast<std::int32_t>(GetVideoMode()); });
    GlobalSpu().Init();
}

void ResetAudioClock() noexcept
{
    s_audio.rate_remainder = 0;
}

void PullSpuSamples(std::int16_t* dst, int frames)
{
    GlobalSpu().PullSamples(dst, frames, XaPullSamples);
}

void PumpAudioVBlank(std::vector<std::int16_t>& out)
{
    BOF3_ZONE_SCOPED_N("SPU::PumpVBlank");
    const int frames = FramesForOneVBlank();
    out.resize(static_cast<std::size_t>(frames) * kChannels);
    PullSpuSamples(out.data(), frames);
}

void SetAudioMusicVolume(float volume)
{
    GlobalSpu().SetMusicVolume(volume);
}

void SetAudioSfxVolume(float volume)
{
    GlobalSpu().SetSfxVolume(volume);
}

std::uint32_t ActiveSpuVoices() noexcept
{
    return GlobalSpu().ActiveVoiceCount();
}

bool CaptureSpuSnapshot(std::vector<std::uint8_t>& spu_out)
{
    spu_out.assign(Spu::SnapshotSize(), 0U);
    if (!GlobalSpu().CaptureSnapshot(spu_out.data(), spu_out.size()))
    {
        spu_out.clear();
        return false;
    }
    return true;
}

bool RestoreSpuSnapshot(std::span<const std::uint8_t> spu_in)
{
    return GlobalSpu().RestoreSnapshot(spu_in.data(), spu_in.size());
}

void SetSndSnapshotHooks(SndSnapshotSizeFn size_fn, SndCaptureSnapshotFn capture_fn,
                         SndRestoreSnapshotFn restore_fn) noexcept
{
    s_audio.snd_snap_size = size_fn;
    s_audio.snd_snap_capture = capture_fn;
    s_audio.snd_snap_restore = restore_fn;
}

bool CaptureSndSnapshot(std::vector<std::uint8_t>& out)
{
    const std::size_t libsnd_bytes =
        s_audio.snd_snap_size != nullptr ? s_audio.snd_snap_size() : 0U;
    out.resize(sizeof(std::uint64_t) + libsnd_bytes);
    const std::uint64_t rem = s_audio.rate_remainder;
    core::MemoryCopy(out.data(), &rem, sizeof(rem));
    if (libsnd_bytes > 0U && s_audio.snd_snap_capture != nullptr)
    {
        if (s_audio.snd_snap_capture(out.data() + sizeof(rem), libsnd_bytes) == 0)
        {
            out.clear();
            return false;
        }
    }
    return true;
}

bool ValidateSndSnapshot(std::span<const std::uint8_t> in) noexcept
{
    const std::size_t libsnd_bytes =
        s_audio.snd_snap_size != nullptr ? s_audio.snd_snap_size() : 0U;
    return in.size() == sizeof(std::uint64_t) + libsnd_bytes;
}

bool RestoreSndSnapshot(std::span<const std::uint8_t> in)
{
    if (!ValidateSndSnapshot(in))
    {
        return false;
    }
    std::uint64_t rem = 0U;
    core::MemoryCopy(&rem, in.data(), sizeof(rem));
    s_audio.rate_remainder = rem;
    const std::size_t libsnd_bytes = in.size() - sizeof(rem);
    if (libsnd_bytes > 0U && s_audio.snd_snap_restore != nullptr)
    {
        return s_audio.snd_snap_restore(in.data() + sizeof(rem), libsnd_bytes) != 0;
    }
    return true;
}

void SetSpuWriteObserver(SpuWriteObserverFn observer, void* user)
{
    SetGlobalSpuWriteObserver(observer, user);
}

} // namespace psx

namespace
{
struct PsyqSpuVoiceAttr
{
    std::uint32_t voice;
    std::uint32_t mask;
    SpuVolume volume;
    SpuVolume volmode;
    SpuVolume volumex;
    std::uint16_t pitch;
    std::uint16_t note;
    std::uint16_t sample_note;
    std::int16_t envx;
    std::uint32_t addr;
    std::uint32_t loop_addr;
    std::int32_t a_mode;
    std::int32_t s_mode;
    std::int32_t r_mode;
    std::uint16_t ar;
    std::uint16_t dr;
    std::uint16_t sr;
    std::uint16_t rr;
    std::uint16_t sl;
    std::uint16_t adsr1;
    std::uint16_t adsr2;
};

struct PsyqSpuCommonAttr
{
    std::uint32_t mask;
    SpuVolume mvol;
    SpuVolume mvolmode;
    SpuVolume mvolx;
    SpuExtAttr cd;
    SpuExtAttr ext;
};

struct PsyqSpuReverbAttr
{
    std::uint32_t mask;
    std::int32_t mode;
    SpuVolume depth;
    std::int32_t delay;
    std::int32_t feedback;
};

constexpr std::size_t kPsyqSpuVoiceAttrSize = 64U;
constexpr std::size_t kPsyqSpuCommonAttrSize = 40U;
constexpr std::size_t kPsyqSpuReverbAttrSize = 20U;

static_assert(sizeof(PsyqSpuVoiceAttr) == kPsyqSpuVoiceAttrSize);
static_assert(sizeof(PsyqSpuCommonAttr) == kPsyqSpuCommonAttrSize);
static_assert(sizeof(PsyqSpuReverbAttr) == kPsyqSpuReverbAttrSize);

template <typename Dst, typename Src> void CopyVoiceAttr(const Src& src, Dst& dst) noexcept
{
    dst.voice = static_cast<decltype(dst.voice)>(src.voice);
    dst.mask = static_cast<decltype(dst.mask)>(src.mask);
    dst.volume = src.volume;
    dst.volmode = src.volmode;
    dst.volumex = src.volumex;
    dst.pitch = src.pitch;
    dst.note = src.note;
    dst.sample_note = src.sample_note;
    dst.envx = src.envx;
    dst.addr = static_cast<decltype(dst.addr)>(src.addr);
    dst.loop_addr = static_cast<decltype(dst.loop_addr)>(src.loop_addr);
    dst.a_mode = src.a_mode;
    dst.s_mode = src.s_mode;
    dst.r_mode = src.r_mode;
    dst.ar = src.ar;
    dst.dr = src.dr;
    dst.sr = src.sr;
    dst.rr = src.rr;
    dst.sl = src.sl;
    dst.adsr1 = src.adsr1;
    dst.adsr2 = src.adsr2;
}

template <typename Dst, typename Src> void CopyReverbAttr(const Src& src, Dst& dst) noexcept
{
    dst.mask = static_cast<decltype(dst.mask)>(src.mask);
    dst.mode = src.mode;
    dst.depth = src.depth;
    dst.delay = src.delay;
    dst.feedback = src.feedback;
}

} // namespace

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    void SpuSetVoiceAttr(PsyqSpuVoiceAttr* arg)
    {
        if (arg == nullptr)
        {
            return;
        }
        SpuVoiceAttr native{};
        CopyVoiceAttr(*arg, native);
        PsxBackend_SpuSetVoiceAttr(&native);
    }

    void SpuGetVoiceAttr(PsyqSpuVoiceAttr* arg)
    {
        if (arg == nullptr)
        {
            return;
        }
        SpuVoiceAttr native{};
        CopyVoiceAttr(*arg, native);
        PsxBackend_SpuGetVoiceAttr(&native);
        CopyVoiceAttr(native, *arg);
    }

    void SpuSetCommonAttr(PsyqSpuCommonAttr* attr)
    {
        if (attr == nullptr)
        {
            return;
        }
        SpuCommonAttr native{
            .mask = attr->mask,
            .mvol = attr->mvol,
            .mvolmode = attr->mvolmode,
            .mvolx = attr->mvolx,
            .cd = attr->cd,
            .ext = attr->ext,
        };
        PsxBackend_SpuSetCommonAttr(&native);
    }

    std::int32_t SpuSetReverbModeParam(PsyqSpuReverbAttr* attr)
    {
        if (attr == nullptr)
        {
            return -1;
        }
        SpuReverbAttr native{};
        CopyReverbAttr(*attr, native);
        return static_cast<std::int32_t>(PsxBackend_SpuSetReverbModeParam(&native));
    }

    void SpuGetReverbModeParam(PsyqSpuReverbAttr* attr)
    {
        if (attr == nullptr)
        {
            return;
        }
        SpuReverbAttr native{};
        CopyReverbAttr(*attr, native);
        PsxBackend_SpuGetReverbModeParam(&native);
        CopyReverbAttr(native, *attr);
    }

    std::int32_t SpuSetReverbDepth(PsyqSpuReverbAttr* attr)
    {
        if (attr == nullptr)
        {
            return -1;
        }
        SpuReverbAttr native{};
        CopyReverbAttr(*attr, native);
        return static_cast<std::int32_t>(PsxBackend_SpuSetReverbDepth(&native));
    }
}
// NOLINTEND(readability-identifier-naming)
