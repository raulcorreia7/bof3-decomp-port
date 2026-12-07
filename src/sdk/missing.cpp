// SDK calls the game makes that PsyZ does not build: implemented here from their documented
// behaviour, or stubs (bof3::Stub) until the critical path needs them.
#include "sdk/stubs.h"

#include <cstdint>
#include <cstdio>
#include <span>

extern "C" {
// PsyZ's libsnd internals (PsyQ decomp, libsnd_private.h).
void _SsSndPause(short access, short seq);  // NOLINT(bugprone-reserved-identifier): PsyZ's name
void _SsSndReplay(short access, short seq);  // NOLINT(bugprone-reserved-identifier): PsyZ's name
void SsUtSetReverbDepth(short left, short right);
void SetAutoVol(short voice);
extern void (*_autovol)(short voice);  // NOLINT(bugprone-reserved-identifier): PsyZ's name
extern char _svm_auto_kof_mode;  // NOLINT(bugprone-reserved-identifier): PsyZ's name
void SetRotMatrix(void* m);
void Psyz_GteLdv0(void* v);
void Psyz_GteRtv0(void);
void Psyz_GteStsv(void* out);
}

namespace {

constexpr short kVoiceCount = 24;  // SPU voices

}  // namespace

namespace {

bof3::StubHit g_stubs[32];
unsigned g_stub_count;

struct Matrix {  // PsyQ MATRIX: 3.12 fixed-point rotation, then translation
    std::int16_t m[3][3];
    std::int32_t t[3];
};

static_assert(sizeof(Matrix) == 32);

struct SVector {
    std::int16_t vx, vy, vz, pad;
};

}  // namespace

namespace bof3 {

void Stub(const char* name) {
    for (unsigned i = 0; i < g_stub_count; ++i) {
        if (g_stubs[i].name == name) {
            ++g_stubs[i].calls;
            return;
        }
    }
    std::fprintf(stderr, "bof3: stub: %s\n", name);
    if (g_stub_count < sizeof(g_stubs) / sizeof(g_stubs[0])) {
        g_stubs[g_stub_count++] = {name, 1};
    }
}

std::span<const StubHit> StubHits() {
    return {g_stubs, g_stub_count};
}

void ReportStubs() {
    if (g_stub_count == 0) {
        return;
    }
    std::fprintf(stderr, "bof3: %u stubs called:", g_stub_count);
    for (unsigned i = 0; i < g_stub_count; ++i) {
        std::fprintf(stderr, " %s x%lu", g_stubs[i].name, g_stubs[i].calls);
    }
    std::fprintf(stderr, "\n");
}

}  // namespace bof3

extern "C" {

// PsyQ's __main runs C++ static constructors; the game has none.
void __main(void) {}  // NOLINT(bugprone-reserved-identifier): the name the game calls

// SYS_StartLogo runs the logo player executable (LOGO/*.EXE) through Exec; until the logo
// builds, the port skips it and returns as Exec does when the program ends.
long Exec(void* /*exec*/, long /*argc*/, char** /*argv*/) {
    bof3::Stub("Exec (logo movie skipped)");
    return 1;
}

// Marks the controller library initialised (libapi); PsyZ's pads need no flag.
void SetInitPadFlag(void) {}

Matrix* MulMatrix2(Matrix* m0, Matrix* m1) {
    SetRotMatrix(m0);
    for (int j = 0; j < 3; ++j) {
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

SVector* ApplyMatrixSV(Matrix* m, SVector* v0, SVector* v1) {
    SetRotMatrix(m);
    Psyz_GteLdv0(v0);
    Psyz_GteRtv0();
    Psyz_GteStsv(v1);
    return v1;
}

// SEP variants of the sequence calls: libsnd forwards them to the per-sequence internals.
void SsSepPause(short access, short seq) {
    _SsSndPause(access, seq);
}

void SsSepReplay(short access, short seq) {
    _SsSndReplay(access, seq);
}

void SsSepSetDecrescendo(short /*unused*/, short /*unused*/, short /*unused*/, long /*unused*/) {
    bof3::Stub("SsSepSetDecrescendo");
}

// PsyQ's SsSetRVol sets the reverb depth, as SsUtSetReverbDepth does.
void SsSetRVol(short left, short right) {
    SsUtSetReverbDepth(left, right);
}

void SeAutoVol(short /*unused*/, short /*unused*/, short /*unused*/, short /*unused*/) {
    bof3::Stub("SeAutoVol");
}

// PsyQ libsnd ut_autov.c (PsyZ's decomp holds it, unbuilt): the volume sweep _SsVmFlush runs.
short SsUtAutoVol(short voice, short start_vol, short end_vol, short delta_time) {
    _autovol = SetAutoVol;
    if (voice < 0 || voice >= kVoiceCount) {
        return -1;
    }
    SeAutoVol(voice, start_vol, end_vol, delta_time);
    return 0;
}

// PsyQ libsnd vs_auto.c: the mode _SsVmFlush reads to key voices off when their sweep ends.
void SsSetAutoKeyOffMode(short mode) {
    _svm_auto_kof_mode = static_cast<char>(mode);
}

}  // extern "C"
