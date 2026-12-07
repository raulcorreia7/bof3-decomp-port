#include "psx/psyq_ext.h"

#include "base/log.h"

#include <array>
#include <cstddef>
#include <cstdint>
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
    void SetRotMatrix(void* m);
    void Psyz_GteLdv0(void* v);
    void Psyz_GteRtv0(void);
    void Psyz_GteStsv(void* out);
}

// NOLINTEND(bugprone-reserved-identifier,readability-identifier-naming)

namespace
{
constexpr short kVoiceCount = 24;
constexpr std::size_t kMaxStubs = 32;
constexpr int kMatrixDim = 3;
constexpr std::size_t kMatrixBytes = 32;

std::array<bof3::StubHit, kMaxStubs> s_stubs{};
std::size_t s_stub_count = 0;

struct Matrix
{
    std::int16_t m[kMatrixDim][kMatrixDim];
    std::int32_t t[kMatrixDim];
};

static_assert(sizeof(Matrix) == kMatrixBytes);

struct SVector
{
    std::int16_t vx, vy, vz, pad;
};

}

namespace bof3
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
    Log::Debug("game",
               "the port does not implement the SDK function \"{}\" yet; the call does nothing",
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
    Log::Warn("game", "{} unimplemented SDK functions were called: {}", s_stub_count, calls);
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
        bof3::Stub("StCdInterrupt (video stream ring; the logo movie is played natively)");
    }

    void SetInitPadFlag(void) {}

    Matrix* MulMatrix2(Matrix* m0, Matrix* m1)
    {
        SetRotMatrix(m0);
        for (int j = 0; j < kMatrixDim; ++j)
        {
            SVector column = {m1->m[0][j], m1->m[1][j], m1->m[2][j], 0};
            Psyz_GteLdv0(&column);
            Psyz_GteRtv0();
            Psyz_GteStsv(&column);
            m1->m[0][j] = column.vx;
            m1->m[1][j] = column.vy;
            m1->m[2][j] = column.vz;
        }
        return m1;
    }

    SVector* ApplyMatrixSV(Matrix* m, SVector* v0, SVector* v1)
    {
        SetRotMatrix(m);
        Psyz_GteLdv0(v0);
        Psyz_GteRtv0();
        Psyz_GteStsv(v1);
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
}
// NOLINTEND(bugprone-reserved-identifier,readability-identifier-naming)
