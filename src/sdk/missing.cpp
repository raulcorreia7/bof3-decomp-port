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
}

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

// m1 = m0 * m1 (rotation part, 3.12 fixed point); libgte MulMatrix2.
Matrix* MulMatrix2(Matrix* m0, Matrix* m1) {
    Matrix r = *m1;
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j) {
            std::int32_t sum = 0;
            for (int k = 0; k < 3; ++k) {
                sum += m0->m[i][k] * m1->m[k][j];
            }
            r.m[i][j] = static_cast<std::int16_t>(sum >> 12);
        }
    }
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j) {
            m1->m[i][j] = r.m[i][j];
        }
    }
    return m1;
}

// v1 = m * v0 (3.12 fixed point); libgte ApplyMatrixSV.
SVector* ApplyMatrixSV(Matrix* m, SVector* v0, SVector* v1) {
    std::int32_t in[3] = {v0->vx, v0->vy, v0->vz};
    std::int16_t out[3];
    for (int i = 0; i < 3; ++i) {
        out[i] = static_cast<std::int16_t>(
            (m->m[i][0] * in[0] + m->m[i][1] * in[1] + m->m[i][2] * in[2]) >> 12);
    }
    v1->vx = out[0];
    v1->vy = out[1];
    v1->vz = out[2];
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

}  // extern "C"
