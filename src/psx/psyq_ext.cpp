#include "psx/psyq_ext.h"

#include "psx/backend.h"
#include "psx/psyq/_abi.h"
#include "psx/psyq/_backend.h"
#include "psx/psyq/libgte.h"
#include "psx/psyq/libspu.h"
#include "psx/vsync.h"

#include "core/log.h"

#include <array>
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <format>
#include <span>
#include <string>

// NOLINTBEGIN(bugprone-reserved-identifier,readability-identifier-naming)
extern "C"
{
    void _SsSndPause(short access, short seq);
    void _SsSndReplay(short access, short seq);
    void SsUtSetReverbDepth(short left, short right);
    void SeAutoVol(short voice, short start, short end, short time);
    void SetAutoVol(short voice);
    extern void (*_autovol)(short voice);
    extern char _svm_auto_kof_mode;
    void PsxBackend_GteLdv0(void* v);
    void PsxBackend_GteRtv0(void);
    void PsxBackend_GteStsv(void* out);
    void PsxBackend_GteStlvnl(void* out);
    std::intptr_t VSyncCallbacks(int ch, void (*f)());
    long GetVideoMode(void);

    // The backend defines u_long as pointer-sized (64-bit on x86_64/arm64), whereas
    // src/psx/psyq/libspu.h uses PS1 32-bit uint32_t fields so game structs match PS1 layout.
    struct BackendSpuVoiceAttr
    {
        psyq_ulong_t voice;
        psyq_ulong_t mask;
        SpuVolume volume;
        SpuVolume volmode;
        SpuVolume volumex;
        uint16_t pitch;
        uint16_t note;
        uint16_t sample_note;
        int16_t envx;
        psyq_ulong_t addr;
        psyq_ulong_t loop_addr;
        int a_mode;
        int s_mode;
        int r_mode;
        uint16_t ar;
        uint16_t dr;
        uint16_t sr;
        uint16_t rr;
        uint16_t sl;
        uint16_t adsr1;
        uint16_t adsr2;
    };

    struct BackendSpuCommonAttr
    {
        psyq_ulong_t mask;
        SpuVolume mvol;
        SpuVolume mvolmode;
        SpuVolume mvolx;
        SpuExtAttr cd;
        SpuExtAttr ext;
    };

    struct BackendSpuReverbAttr
    {
        psyq_ulong_t mask;
        int mode;
        SpuVolume depth;
        int delay;
        int feedback;
    };

    void PsxBackend_SpuSetVoiceAttr(BackendSpuVoiceAttr* attr);
    void PsxBackend_SpuGetVoiceAttr(BackendSpuVoiceAttr* attr);
    void PsxBackend_SpuSetCommonAttr(BackendSpuCommonAttr* attr);
    psx_long_t PsxBackend_SpuSetReverbModeParam(BackendSpuReverbAttr* attr);
    void PsxBackend_SpuGetReverbModeParam(BackendSpuReverbAttr* attr);
    psx_long_t PsxBackend_SpuSetReverbDepth(BackendSpuReverbAttr* attr);
}

// NOLINTEND(bugprone-reserved-identifier,readability-identifier-naming)

namespace
{
constexpr short kVoiceCount = 24;
constexpr std::size_t kMaxStubs = 32;
constexpr int kMatrixDim = 3;

std::array<psx::StubHit, kMaxStubs> s_stubs{};
std::size_t s_stub_count = 0;

}

namespace psx
{
void Stub(const char* name)
{
    for (std::size_t i = 0; i < s_stub_count; ++i)
    {
        if (s_stubs[i].name == name)
        {
            ++s_stubs[i].calls;
            return;
        }
    }
    core::Log::Debug(
        "game", "the port does not implement the SDK function \"{}\" yet; the call does nothing",
        name);
    if (s_stub_count < s_stubs.size())
    {
        s_stubs[s_stub_count++] = {name, 1};
    }
}

std::span<const StubHit> StubHits()
{
    return {s_stubs.data(), s_stub_count};
}

void ReportStubs()
{
    if (s_stub_count == 0)
    {
        return;
    }
    std::string calls;
    for (std::size_t i = 0; i < s_stub_count; ++i)
    {
        calls += std::format("{}{} x{}", i == 0 ? "" : ", ", s_stubs[i].name, s_stubs[i].calls);
    }
    core::Log::Warn("game", "{} unimplemented SDK functions were called: {}", s_stub_count, calls);
}

bool IsPalVideoMode()
{
    return GetVideoMode() != 0;
}

void SetPadBuffer(int port, std::span<const char> buffer)
{
    static_assert(kPadBufferSize == static_cast<std::size_t>(PSYZ_PAD_BUF_LEN));
    PsxBackend_PadsSet(port, buffer.data(), static_cast<int>(buffer.size()));
}

void SetVSyncHook(void (*callback)())
{
    PsxBackend_SetVSyncCb(callback);
}

void SetVSyncChannelCallback(int channel, void (*callback)())
{
    VSyncCallbacks(channel, callback);
}

}

// NOLINTBEGIN(bugprone-reserved-identifier,readability-identifier-naming)
extern "C"
{
#if !defined(__MINGW32__)
    // MinGW's CRT already supplies an idempotent __main() for C++ static constructors;
    // defining a stub here would shadow CRT init and pull this object into Windows tests.
    void __main(void) {}
#endif

    void StCdInterrupt(void)
    {
        psx::Stub("StCdInterrupt (video stream ring; the logo movie is played natively)");
    }

    void SetInitPadFlag(void) {}

    int PsxBackend_QuitRequested(void)
    {
        return 0;
    }

#if defined(__GNUC__) || defined(__clang__)
    __attribute__((format(printf, 5, 6)))
#endif
    // NOLINTNEXTLINE(cert-dcl50-cpp)
    void
    PsxBackend_Log(unsigned int level, const char* file, unsigned int line, const char* func,
                   const char* fmt, ...)
    {
        core::LogLevel mapped = core::LogLevel::Error;
        if (level == 0U)
        {
            mapped = core::LogLevel::Debug;
        }
        else if (level == 1U)
        {
            mapped = core::LogLevel::Info;
        }
        else if (level == 2U)
        {
            mapped = core::LogLevel::Warn;
        }
        if (mapped > core::Log::GetLevel())
        {
            return;
        }
        constexpr std::size_t kLogBufSize = 1024U;
        std::array<char, kLogBufSize> buf{};
        va_list args;
        va_start(args, fmt);
        const int n = std::vsnprintf(buf.data(), buf.size(), fmt, args);
        va_end(args);
        if (n < 0)
        {
            buf[0] = '\0';
        }
        const char* safe_file = file != nullptr ? file : "";
        const char* safe_func = func != nullptr ? func : "";
        core::Log::Print(mapped, "psyz", "[{}:{}][{}] {}", safe_file, line, safe_func, buf.data());
    }

    MATRIX* MulMatrix2(MATRIX* m0, MATRIX* m1)
    {
        SetRotMatrix(m0);
        for (int j = 0; j < kMatrixDim; ++j)
        {
            SVECTOR column = {m1->m[0][j], m1->m[1][j], m1->m[2][j], 0};
            PsxBackend_GteLdv0(&column);
            PsxBackend_GteRtv0();
            PsxBackend_GteStsv(&column);
            m1->m[0][j] = column.vx;
            m1->m[1][j] = column.vy;
            m1->m[2][j] = column.vz;
        }
        return m1;
    }

    VECTOR* ApplyMatrix(MATRIX* m, SVECTOR* v0, VECTOR* v1)
    {
        SetRotMatrix(m);
        PsxBackend_GteLdv0(v0);
        PsxBackend_GteRtv0();
        PsxBackend_GteStlvnl(v1);
        return v1;
    }

    VECTOR* ApplyRotMatrix(SVECTOR* v0, VECTOR* v1)
    {
        PsxBackend_GteLdv0(v0);
        PsxBackend_GteRtv0();
        PsxBackend_GteStlvnl(v1);
        return v1;
    }

    SVECTOR* ApplyMatrixSV(MATRIX* m, SVECTOR* v0, SVECTOR* v1)
    {
        SetRotMatrix(m);
        PsxBackend_GteLdv0(v0);
        PsxBackend_GteRtv0();
        PsxBackend_GteStsv(v1);
        return v1;
    }

    void SsSepPause(short access, short seq)
    {
        _SsSndPause(access, seq);
    }

    void SsSepReplay(short access, short seq)
    {
        _SsSndReplay(access, seq);
    }

    void SsSetRVol(short left, short right)
    {
        SsUtSetReverbDepth(left, right);
    }

    short SsUtAutoVol(short voice, short start_vol, short end_vol, short delta_time)
    {
        _autovol = SetAutoVol;
        if (voice < 0 || voice >= kVoiceCount)
        {
            return -1;
        }
        SeAutoVol(voice, start_vol, end_vol, delta_time);
        return 0;
    }

    void SsSetAutoKeyOffMode(short mode)
    {
        _svm_auto_kof_mode = static_cast<char>(mode);
    }

    void SpuSetVoiceAttr(SpuVoiceAttr* arg)
    {
        BackendSpuVoiceAttr native{};
        native.voice = arg->voice;
        native.mask = arg->mask;
        native.volume = arg->volume;
        native.volmode = arg->volmode;
        native.volumex = arg->volumex;
        native.pitch = arg->pitch;
        native.note = arg->note;
        native.sample_note = arg->sample_note;
        native.envx = arg->envx;
        native.addr = arg->addr;
        native.loop_addr = arg->loop_addr;
        native.a_mode = arg->a_mode;
        native.s_mode = arg->s_mode;
        native.r_mode = arg->r_mode;
        native.ar = arg->ar;
        native.dr = arg->dr;
        native.sr = arg->sr;
        native.rr = arg->rr;
        native.sl = arg->sl;
        native.adsr1 = arg->adsr1;
        native.adsr2 = arg->adsr2;
        PsxBackend_SpuSetVoiceAttr(&native);
    }

    void SpuGetVoiceAttr(SpuVoiceAttr* arg)
    {
        BackendSpuVoiceAttr native{};
        native.voice = arg->voice;
        PsxBackend_SpuGetVoiceAttr(&native);
        arg->mask = static_cast<uint32_t>(native.mask);
        arg->volume = native.volume;
        arg->volmode = native.volmode;
        arg->volumex = native.volumex;
        arg->pitch = native.pitch;
        arg->note = native.note;
        arg->sample_note = native.sample_note;
        arg->envx = native.envx;
        arg->addr = static_cast<uint32_t>(native.addr);
        arg->loop_addr = static_cast<uint32_t>(native.loop_addr);
        arg->a_mode = native.a_mode;
        arg->s_mode = native.s_mode;
        arg->r_mode = native.r_mode;
        arg->ar = native.ar;
        arg->dr = native.dr;
        arg->sr = native.sr;
        arg->rr = native.rr;
        arg->sl = native.sl;
        arg->adsr1 = native.adsr1;
        arg->adsr2 = native.adsr2;
    }

    void SpuSetCommonAttr(SpuCommonAttr* attr)
    {
        BackendSpuCommonAttr native{};
        native.mask = attr->mask;
        native.mvol = attr->mvol;
        native.mvolmode = attr->mvolmode;
        native.mvolx = attr->mvolx;
        native.cd = attr->cd;
        native.ext = attr->ext;
        PsxBackend_SpuSetCommonAttr(&native);
    }

    psx_long_t SpuSetReverbModeParam(SpuReverbAttr* attr)
    {
        BackendSpuReverbAttr native{};
        native.mask = attr->mask;
        native.mode = attr->mode;
        native.depth = attr->depth;
        native.delay = attr->delay;
        native.feedback = attr->feedback;
        return PsxBackend_SpuSetReverbModeParam(&native);
    }

    void SpuGetReverbModeParam(SpuReverbAttr* attr)
    {
        BackendSpuReverbAttr native{};
        PsxBackend_SpuGetReverbModeParam(&native);
        attr->mode = native.mode;
        attr->depth = native.depth;
        attr->delay = native.delay;
        attr->feedback = native.feedback;
    }

    psx_long_t SpuSetReverbDepth(SpuReverbAttr* attr)
    {
        BackendSpuReverbAttr native{};
        native.mask = attr->mask;
        native.mode = attr->mode;
        native.depth = attr->depth;
        native.delay = attr->delay;
        native.feedback = attr->feedback;
        return PsxBackend_SpuSetReverbDepth(&native);
    }
}
// NOLINTEND(bugprone-reserved-identifier,readability-identifier-naming)
