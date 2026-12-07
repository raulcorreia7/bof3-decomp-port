// PsyQ 3.7 GPU packet functions on retail layouts.
//
// The game builds packets and ordering tables the PS1 way: a tag word holding the
// packet's word count in its top byte and the low 24 bits of the next packet's address,
// then the GP0 words. RAM sits at its PS1 address, so a 24-bit link plus 0x80000000 is a
// valid host pointer. PsyZ's own versions use a wider tag (renamed psyz_* in the port's
// copy of the library); these walk retail packets and hand the GP0 words to PsyZ's GPU,
// as the PS1's DMA hands them to the GPU. GP0 encodings: psx-spx, "GPU".
#include "gpu_tag.h"

#include <cstdint>

extern "C" {
void Psyz_GpuWriteGP0(unsigned int word);
int Psyz_GpuExeque(void);
}

namespace {

using bof3::sdk::gpu::Addr24;
using bof3::sdk::gpu::kTermAddr;
using bof3::sdk::gpu::SetAddr;
using bof3::sdk::gpu::SetLen;
using bof3::sdk::gpu::u32;
using bof3::sdk::gpu::Words;

constexpr u32 kRamKseg0 = 0x80000000u;
constexpr u32 kMaxPackets = 1u << 20;  // a ring in a broken table stops here
constexpr int kNtscDitherFieldLines = 256;
constexpr u32 kPsyzQueueWordsPerFlush = 0x2000u;

// Retail records (PsyQ 3.7 libgpu.h, 32-bit u_long).
struct Rect {
    std::int16_t x, y, w, h;
};

struct DrawEnv {
    Rect clip;
    std::int16_t ofs[2];
    Rect tw;
    std::uint16_t tpage;
    std::uint8_t dtd, dfe, isbg, r0, g0, b0;
    u32 dr_env[16];  // DR_ENV: tag + 15 words
};

static_assert(sizeof(Rect) == 8);
static_assert(sizeof(DrawEnv) == 92);

// GP0(E1h) draw mode, for the standard 1 MB VRAM GPU (GetGraphType() == 0).
u32 DrawModeWord(int dfe, int dtd, int tpage) {
    return 0xE1000000u | (dtd ? 0x0200u : 0u) | (dfe ? 0x0400u : 0u) |
           (static_cast<u32>(tpage) & 0x9FFu);
}

// GP0(E2h) texture window in 8-pixel steps; zero when there is none.
u32 TexWindowWord(const Rect* tw) {
    if (!tw) {
        return 0;
    }
    u32 mask_x = ((-tw->w) & 0xFF) >> 3;
    u32 mask_y = ((-tw->h) & 0xFF) >> 3;
    u32 off_x = (tw->x & 0xFF) >> 3;
    u32 off_y = (tw->y & 0xFF) >> 3;
    return 0xE2000000u | (off_y << 15) | (off_x << 10) | (mask_y << 5) | mask_x;
}

u32 AreaTopLeftWord(int x, int y) {
    return 0xE3000000u | ((static_cast<u32>(y) & 0x3FF) << 10) | (x & 0x3FF);
}

u32 AreaBottomRightWord(int x, int y) {
    return 0xE4000000u | ((static_cast<u32>(y) & 0x3FF) << 10) | (x & 0x3FF);
}

u32 OffsetWord(int x, int y) {
    return 0xE5000000u | ((static_cast<u32>(y) & 0x7FF) << 11) | (x & 0x7FF);
}

}  // namespace

extern "C" {

// --- ordering tables -----------------------------------------------------------------

u32* ClearOTag(u32* ot, int n) {
    for (int i = 0; i + 1 < n; ++i) {
        ot[i] = Addr24(&ot[i + 1]);
    }
    if (n > 0) {
        ot[n - 1] = kTermAddr;
    }
    return ot;
}

u32* ClearOTagR(u32* ot, int n) {
    for (int i = n - 1; i > 0; --i) {
        ot[i] = Addr24(&ot[i - 1]);
    }
    if (n > 0) {
        ot[0] = kTermAddr;
    }
    return ot;
}

void DrawOTag(u32* p) {
    u32 queued = 0;
    for (u32 n = 0; p && n < kMaxPackets; ++n) {
        u32 tag = p[0];
        u32 len = tag >> 24;
        queued += len;
        if (queued > kPsyzQueueWordsPerFlush) {
            Psyz_GpuExeque();
            queued = len;
        }
        for (u32 i = 1; i <= len; ++i) {
            Psyz_GpuWriteGP0(p[i]);
        }
        u32 next = tag & kTermAddr;
        if (next == kTermAddr) {
            break;
        }
        p = reinterpret_cast<u32*>(static_cast<std::uintptr_t>(kRamKseg0 | next));
    }
}

void AddPrim(void* ot, void* p) {
    SetAddr(p, Words(ot)[0]);
    SetAddr(ot, Addr24(p));
}

void AddPrims(void* ot, void* p0, void* p1) {
    SetAddr(p1, Words(ot)[0]);
    SetAddr(ot, Addr24(p0));
}

void CatPrim(void* p0, void* p1) {
    SetAddr(p0, Addr24(p1));
}

// --- drawing environment ---------------------------------------------------------------

DrawEnv* PutDrawEnv(DrawEnv* env) {
    const Rect& c = env->clip;
    Psyz_GpuWriteGP0(AreaTopLeftWord(c.x, c.y));
    Psyz_GpuWriteGP0(AreaBottomRightWord(c.x + c.w - 1, c.y + c.h - 1));
    Psyz_GpuWriteGP0(OffsetWord(env->ofs[0], env->ofs[1]));
    Psyz_GpuWriteGP0(DrawModeWord(env->dfe, env->dtd, env->tpage));
    Psyz_GpuWriteGP0(TexWindowWord(&env->tw));
    Psyz_GpuWriteGP0(0xE6000000u);
    if (env->isbg) {
        Psyz_GpuWriteGP0(0x02000000u | (u32{env->b0} << 16) | (u32{env->g0} << 8) | env->r0);
        Psyz_GpuWriteGP0((static_cast<u32>(c.y) << 16) | static_cast<std::uint16_t>(c.x));
        Psyz_GpuWriteGP0((static_cast<u32>(c.h) << 16) | static_cast<std::uint16_t>(c.w));
    }
    return env;
}

void DrawOTagEnv(u32* p, DrawEnv* env) {
    PutDrawEnv(env);
    DrawOTag(p);
}

DrawEnv* SetDefDrawEnv(DrawEnv* env, int x, int y, int w, int h) {
    env->clip = {static_cast<std::int16_t>(x), static_cast<std::int16_t>(y),
                 static_cast<std::int16_t>(w), static_cast<std::int16_t>(h)};
    env->ofs[0] = static_cast<std::int16_t>(x);
    env->ofs[1] = static_cast<std::int16_t>(y);
    env->tw = {};
    env->tpage = 0x0A;
    env->dtd = 1;
    env->dfe = h <= kNtscDitherFieldLines ? 1 : 0;
    env->isbg = 0;
    env->r0 = env->g0 = env->b0 = 0;
    return env;
}

// --- drawing-environment packets -------------------------------------------------------

void SetDrawMode(void* p, int dfe, int dtd, int tpage, Rect* tw) {
    SetLen(p, 2);
    Words(p)[1] = DrawModeWord(dfe, dtd, tpage);
    Words(p)[2] = TexWindowWord(tw);
}

void SetTexWindow(void* p, Rect* tw) {
    SetLen(p, 2);
    Words(p)[1] = TexWindowWord(tw);
    Words(p)[2] = 0;
}

void SetDrawArea(void* p, Rect* r) {
    SetLen(p, 2);
    Words(p)[1] = AreaTopLeftWord(r->x, r->y);
    Words(p)[2] = AreaBottomRightWord(r->x + r->w - 1, r->y + r->h - 1);
}

void SetDrawMove(void* p, Rect* rect, int x, int y) {
    if (rect->w == 0 || rect->h == 0) {
        SetLen(p, 0);
        return;
    }
    SetLen(p, 5);
    Words(p)[1] = 0x01000000u;  // flush the texture cache
    Words(p)[2] = 0x80000000u;  // VRAM to VRAM copy
    Words(p)[3] = (static_cast<u32>(rect->y) << 16) | static_cast<std::uint16_t>(rect->x);
    Words(p)[4] = (static_cast<u32>(y) << 16) | static_cast<std::uint16_t>(x);
    Words(p)[5] = (static_cast<u32>(rect->h) << 16) | static_cast<std::uint16_t>(rect->w);
}

}  // extern "C"
