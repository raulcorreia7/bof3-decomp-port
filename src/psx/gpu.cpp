#include "psx/psyq/libgpu.h"

#include "gpu_tag.h"

#include <array>
#include <cstddef>
#include <cstdint>

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    void Psyz_GpuWriteGP0(unsigned int word);
    int Psyz_GpuExeque(void);
}

// NOLINTEND(readability-identifier-naming)

namespace
{
using psx::GpuAddr24;
using psx::GpuDecodeAddr24;
using psx::GpuSetAddr;
using psx::GpuSetLen;
using psx::GpuWords;
using psx::kGpuLenShift;
using psx::kGpuTermAddr;

constexpr std::uint32_t kMaxPackets = 1U << 20U;
constexpr int kNtscDitherFieldLines = 256;
constexpr std::uint32_t kPsyzQueueWordsPerFlush = 0x2000U;

using DrawSyncCbFn = void (*)();
DrawSyncCbFn s_draw_sync_cb = nullptr;

constexpr std::uint32_t kGp0ClearCache = 0x01000000U;
constexpr std::uint32_t kGp0FillRect = 0x02000000U;
constexpr std::uint32_t kGp0VramCopy = 0x80000000U;
constexpr std::uint32_t kGp0DrawMode = 0xE1000000U;
constexpr std::uint32_t kGp0TexWindow = 0xE2000000U;
constexpr std::uint32_t kGp0AreaTopLeft = 0xE3000000U;
constexpr std::uint32_t kGp0AreaBottomRight = 0xE4000000U;
constexpr std::uint32_t kGp0DrawOffset = 0xE5000000U;
constexpr std::uint32_t kGp0MaskBit = 0xE6000000U;

constexpr std::uint32_t kDrawModeDitherBit = 0x0200U;
constexpr std::uint32_t kDrawModeDisplayAreaBit = 0x0400U;
constexpr std::uint32_t kDrawModeTpageMask = 0x09FFU;
constexpr std::uint16_t kDefaultTpage = 0x000AU;

constexpr std::uint32_t kTexWindowByteMask = 0xFFU;
constexpr unsigned kTexWindowStepShift = 3U;
constexpr unsigned kTexWindowMaskYShift = 5U;
constexpr unsigned kTexWindowOffXShift = 10U;
constexpr unsigned kTexWindowOffYShift = 15U;

constexpr std::uint32_t kAreaCoordMask = 0x3FFU;
constexpr unsigned kAreaYShift = 10U;
constexpr std::uint32_t kOffsetCoordMask = 0x7FFU;
constexpr unsigned kOffsetYShift = 11U;

constexpr unsigned kColorGreenShift = 8U;
constexpr unsigned kColorBlueShift = 16U;
constexpr unsigned kCoordHighShift = 16U;

constexpr std::uint32_t kDrawMoveWords = 5U;
constexpr std::size_t kDrawMoveSrcWord = 3;
constexpr std::size_t kDrawMoveDstWord = 4;
constexpr std::size_t kDrawMoveSizeWord = 5;

std::uint32_t PackXY(int x, int y)
{
    return (static_cast<std::uint32_t>(y) << kCoordHighShift) | static_cast<std::uint16_t>(x);
}

std::uint32_t DrawModeWord(int dfe, int dtd, int tpage)
{
    return kGp0DrawMode | (dtd != 0 ? kDrawModeDitherBit : 0U) |
           (dfe != 0 ? kDrawModeDisplayAreaBit : 0U) |
           (static_cast<std::uint32_t>(tpage) & kDrawModeTpageMask);
}

std::uint32_t TexWindowWord(const RECT* tw)
{
    if (tw == nullptr)
    {
        return 0;
    }
    const std::uint32_t mask_x =
        (static_cast<std::uint32_t>(-tw->w) & kTexWindowByteMask) >> kTexWindowStepShift;
    const std::uint32_t mask_y =
        (static_cast<std::uint32_t>(-tw->h) & kTexWindowByteMask) >> kTexWindowStepShift;
    const std::uint32_t off_x =
        (static_cast<std::uint32_t>(tw->x) & kTexWindowByteMask) >> kTexWindowStepShift;
    const std::uint32_t off_y =
        (static_cast<std::uint32_t>(tw->y) & kTexWindowByteMask) >> kTexWindowStepShift;
    return kGp0TexWindow | (off_y << kTexWindowOffYShift) | (off_x << kTexWindowOffXShift) |
           (mask_y << kTexWindowMaskYShift) | mask_x;
}

std::uint32_t CoordPairWord(std::uint32_t opcode, int x, int y, std::uint32_t mask, unsigned shift)
{
    return opcode | ((static_cast<std::uint32_t>(y) & mask) << shift) |
           (static_cast<std::uint32_t>(x) & mask);
}

std::uint32_t* ClearOrderingTable(std::uint32_t* ot, int n, bool reverse)
{
    if (n <= 0)
    {
        return ot;
    }
    if (reverse)
    {
        for (int i = n - 1; i > 0; --i)
        {
            ot[i] = GpuAddr24(&ot[i - 1]);
        }
        ot[0] = kGpuTermAddr;
    }
    else
    {
        for (int i = 0; i + 1 < n; ++i)
        {
            ot[i] = GpuAddr24(&ot[i + 1]);
        }
        ot[n - 1] = kGpuTermAddr;
    }
    return ot;
}

std::uint32_t EncodeDrawEnvWords(const DRAWENV& env, std::uint32_t* out)
{
    const RECT& c = env.clip;
    std::uint32_t count = 0;
    out[count++] = CoordPairWord(kGp0AreaTopLeft, c.x, c.y, kAreaCoordMask, kAreaYShift);
    out[count++] = CoordPairWord(kGp0AreaBottomRight, c.x + c.w - 1, c.y + c.h - 1, kAreaCoordMask,
                                 kAreaYShift);
    out[count++] =
        CoordPairWord(kGp0DrawOffset, env.ofs[0], env.ofs[1], kOffsetCoordMask, kOffsetYShift);
    out[count++] = DrawModeWord(env.dfe, env.dtd, env.tpage);
    out[count++] = TexWindowWord(&env.tw);
    out[count++] = kGp0MaskBit;
    if (env.isbg != 0)
    {
        out[count++] = kGp0FillRect | (std::uint32_t{env.b0} << kColorBlueShift) |
                       (std::uint32_t{env.g0} << kColorGreenShift) | env.r0;
        out[count++] = PackXY(c.x, c.y);
        out[count++] = PackXY(c.w, c.h);
    }
    return count;
}

}

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    std::uint32_t* ClearOTag(std::uint32_t* ot, int n)
    {
        return ClearOrderingTable(ot, n, false);
    }

    std::uint32_t* ClearOTagR(std::uint32_t* ot, int n)
    {
        return ClearOrderingTable(ot, n, true);
    }

    void DrawOTag(std::uint32_t* p)
    {
        if (p == nullptr)
        {
            return;
        }
        std::uint32_t queued = 0;
        for (std::uint32_t n = 0; p != nullptr && n < kMaxPackets; ++n)
        {
            const std::uint32_t tag = p[0];
            const std::uint32_t len = tag >> kGpuLenShift;
            queued += len;
            if (queued > kPsyzQueueWordsPerFlush)
            {
                Psyz_GpuExeque();
                queued = len;
            }
            for (std::uint32_t i = 1; i <= len; ++i)
            {
                Psyz_GpuWriteGP0(p[i]);
            }
            const std::uint32_t next = tag & kGpuTermAddr;
            if (next == kGpuTermAddr)
            {
                break;
            }
            p = static_cast<std::uint32_t*>(GpuDecodeAddr24(next));
        }
    }

    void AddPrim(void* ot, void* p)
    {
        GpuSetAddr(p, GpuWords(ot)[0]);
        GpuSetAddr(ot, GpuAddr24(p));
    }

    void AddPrims(void* ot, void* p0, void* p1)
    {
        GpuSetAddr(p1, GpuWords(ot)[0]);
        GpuSetAddr(ot, GpuAddr24(p0));
    }

    void CatPrim(void* p0, void* p1)
    {
        GpuSetAddr(p0, GpuAddr24(p1));
    }

    int DrawSync(int mode)
    {
        Psyz_GpuExeque();
        if (mode == 0 && s_draw_sync_cb != nullptr)
        {
            s_draw_sync_cb();
        }
        return 0;
    }

    std::uintptr_t DrawSyncCallback(void (*func)())
    {
        DrawSyncCbFn prev = s_draw_sync_cb;
        s_draw_sync_cb = func;
        return reinterpret_cast<std::uintptr_t>(prev);
    }

    DRAWENV* PutDrawEnv(DRAWENV* env)
    {
        constexpr std::size_t kMaxDrawEnvWords = 9U;
        std::array<std::uint32_t, kMaxDrawEnvWords> words{};
        const std::uint32_t count = EncodeDrawEnvWords(*env, words.data());
        for (std::uint32_t i = 0; i < count; ++i)
        {
            Psyz_GpuWriteGP0(words[i]);
        }
        return env;
    }

    void SetDrawEnv(DR_ENV* dr_env, DRAWENV* env)
    {
        if (dr_env == nullptr || env == nullptr)
        {
            return;
        }
        const std::uint32_t count = EncodeDrawEnvWords(*env, dr_env->code);
        GpuSetLen(dr_env, count);
    }

    void DrawOTagEnv(std::uint32_t* p, DRAWENV* env)
    {
        PutDrawEnv(env);
        DrawOTag(p);
    }

    DRAWENV* SetDefDrawEnv(DRAWENV* env, int x, int y, int w, int h)
    {
        env->clip = {static_cast<std::int16_t>(x), static_cast<std::int16_t>(y),
                     static_cast<std::int16_t>(w), static_cast<std::int16_t>(h)};
        env->ofs[0] = static_cast<std::int16_t>(x);
        env->ofs[1] = static_cast<std::int16_t>(y);
        env->tw = {};
        env->tpage = kDefaultTpage;
        env->dtd = 1;
        env->dfe = h <= kNtscDitherFieldLines ? 1 : 0;
        env->isbg = 0;
        env->r0 = env->g0 = env->b0 = 0;
        return env;
    }

    void SetDrawMode(DR_MODE* p, int dfe, int dtd, int tpage, RECT* tw)
    {
        GpuSetLen(p, 2);
        GpuWords(p)[1] = DrawModeWord(dfe, dtd, tpage);
        GpuWords(p)[2] = TexWindowWord(tw);
    }

    void SetTexWindow(DR_TWIN* p, RECT* tw)
    {
        GpuSetLen(p, 2);
        GpuWords(p)[1] = TexWindowWord(tw);
        GpuWords(p)[2] = 0;
    }

    void SetDrawArea(DR_AREA* p, RECT* r)
    {
        GpuSetLen(p, 2);
        GpuWords(p)[1] = CoordPairWord(kGp0AreaTopLeft, r->x, r->y, kAreaCoordMask, kAreaYShift);
        GpuWords(p)[2] = CoordPairWord(kGp0AreaBottomRight, r->x + r->w - 1, r->y + r->h - 1,
                                       kAreaCoordMask, kAreaYShift);
    }

    void SetDrawMove(DR_MOVE* p, RECT* rect, int x, int y)
    {
        if (rect->w == 0 || rect->h == 0)
        {
            GpuSetLen(p, 0);
            return;
        }
        GpuSetLen(p, kDrawMoveWords);
        GpuWords(p)[1] = kGp0ClearCache;
        GpuWords(p)[2] = kGp0VramCopy;
        GpuWords(p)[kDrawMoveSrcWord] = PackXY(rect->x, rect->y);
        GpuWords(p)[kDrawMoveDstWord] = PackXY(x, y);
        GpuWords(p)[kDrawMoveSizeWord] = PackXY(rect->w, rect->h);
    }
}
// NOLINTEND(readability-identifier-naming)
