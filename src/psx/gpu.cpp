#include "psx/psyq/libetc.h"
#include "psx/psyq/libgpu.h"

#include "gpu_sdl3_internal.h"
#include "gpu_tag.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>

namespace psx
{
using Gp0PacketObserverFn = void (*)(const std::uint32_t* words, std::uint32_t count);
void SetGp0PacketObserver(Gp0PacketObserverFn observer) noexcept;
}

namespace
{
using psx::GpuAddr24;
using psx::GpuDecodeAddr24;
using psx::GpuSetAddr;
using psx::GpuSetLen;
using psx::GpuWords;
using psx::kGpuLenShift;
using psx::kGpuTermAddr;
using psx::gpu_detail::kVramHeight;
using psx::gpu_detail::kVramWidth;

constexpr std::uint32_t kMaxPackets = 1U << 20U;
constexpr int kNtscDitherFieldLines = 256;
constexpr int kPalDitherFieldLines = 288;

constexpr std::uint32_t kGp0ClearCache = 0x01000000U;
constexpr std::uint32_t kGp0FillRect = 0x02000000U;
constexpr std::uint32_t kGp0VramCopy = 0x80000000U;
constexpr std::uint32_t kGp0DrawMode = 0xE1000000U;
constexpr std::uint32_t kGp0TexWindow = 0xE2000000U;
constexpr std::uint32_t kGp0AreaTopLeft = 0xE3000000U;
constexpr std::uint32_t kGp0AreaBottomRight = 0xE4000000U;
constexpr std::uint32_t kGp0DrawOffset = 0xE5000000U;
constexpr std::uint32_t kGp0MaskBit = 0xE6000000U;

constexpr std::uint8_t kOpNop = 0x00U;
constexpr std::uint8_t kOpClearCache = 0x01U;
constexpr std::uint8_t kOpFillRect = 0x02U;
constexpr std::uint8_t kOpPrimMin = 0x20U;
constexpr std::uint8_t kOpPrimMax = 0x80U;
constexpr std::uint8_t kOpVramCopy = 0x80U;
constexpr std::uint8_t kOpDrawMode = 0xE1U;
constexpr std::uint8_t kOpTexWindow = 0xE2U;
constexpr std::uint8_t kOpAreaStart = 0xE3U;
constexpr std::uint8_t kOpAreaEnd = 0xE4U;
constexpr std::uint8_t kOpDrawOffset = 0xE5U;
constexpr std::uint8_t kOpMaskBit = 0xE6U;

constexpr std::uint32_t kDrawModeDitherBit = 0x0200U;
constexpr std::uint32_t kDrawModeDisplayAreaBit = 0x0400U;
constexpr std::uint32_t kDrawModeTpageMask = 0x09FFU;
constexpr std::uint16_t kDefaultTpage = 0x000AU;

constexpr std::uint32_t kTexWindowByteMask = 0xFFU;
constexpr unsigned kTexWindowStepShift = 3U;
constexpr unsigned kTexWindowMaskYShift = 5U;
constexpr unsigned kTexWindowOffXShift = 10U;
constexpr unsigned kTexWindowOffYShift = 15U;
constexpr std::uint32_t kTexWindow5Mask = 0x1FU;

constexpr std::uint32_t kAreaCoordMask = 0x3FFU;
constexpr unsigned kAreaYShift = 10U;
constexpr std::uint32_t kOffsetCoordMask = 0x7FFU;
constexpr unsigned kOffsetYShift = 11U;
constexpr int kOffsetSignBit = 0x400;
constexpr int kOffsetSignSub = 0x800;

constexpr unsigned kColorGreenShift = 8U;
constexpr unsigned kColorBlueShift = 16U;
constexpr unsigned kCoordHighShift = 16U;
constexpr unsigned kOpcodeShift = 24U;
constexpr std::uint32_t kByteMask = 0xFFU;
constexpr std::uint32_t kHalfMask = 0xFFFFU;

constexpr std::uint32_t kDrawMoveWords = 5U;
constexpr std::size_t kDrawMoveSrcWord = 3;
constexpr std::size_t kDrawMoveDstWord = 4;
constexpr std::size_t kDrawMoveSizeWord = 5;
constexpr std::size_t kMaxPendingStoreTracking = 64U;

constexpr int kScreenHorizBase = 0x260;
constexpr int kScreenHorizScale = 10;
constexpr int kScreenHorizDefault = 2560;
constexpr int kScreenHorizMin = 500;
constexpr int kScreenHorizMax = 3290;
constexpr int kScreenHorizMinSpan = 0x50;
constexpr int kScreenVertNtscBase = 0x10;
constexpr int kScreenVertPalBase = 0x13;
constexpr int kScreenVertDefault = 240;
constexpr int kScreenVertNtscMax = 256;
constexpr int kScreenVertPalMax = 310;
constexpr int kDispWidth280 = 280;
constexpr int kDispWidth352 = 352;
constexpr int kDispWidth400 = 400;
constexpr int kDispWidth560 = 560;
constexpr int kClut256Width = 256;
constexpr int kClut16Width = 16;
constexpr int kTPage4BppDiv = 4;
constexpr int kResetModeMask = 7;
constexpr int kResetModeQuick = 3;
constexpr int kResetModeAlt = 5;
constexpr int kMaxDrawLoadWords = 12;
constexpr int kDrawLoadHeaderWords = 4;
constexpr std::uint32_t kGp0LoadImage = 0xA0000000U;

struct PendingStoreRange
{
    const std::uint8_t* ptr = nullptr;
    std::size_t bytes = 0;
};

using DrawSyncCbFn = void (*)();
DrawSyncCbFn s_draw_sync_cb = nullptr;
psx::Gp0PacketObserverFn s_gp0_observer = nullptr;
std::array<PendingStoreRange, kMaxPendingStoreTracking> s_pending_stores{};
std::size_t s_pending_store_count = 0U;
bool s_gpu_busy = false;
int s_graph_debug = 0;
DRAWENV s_draw_env{};
DISPENV s_disp_env{};

int SignExtend11(std::uint32_t v) noexcept
{
    const int x = static_cast<int>(v & kOffsetCoordMask);
    return (x & kOffsetSignBit) != 0 ? (x - kOffsetSignSub) : x;
}

std::uint32_t PackXY(int x, int y) noexcept
{
    return (static_cast<std::uint32_t>(y) << kCoordHighShift) | static_cast<std::uint16_t>(x);
}

std::uint32_t DrawModeWord(int dfe, int dtd, int tpage) noexcept
{
    return kGp0DrawMode | (dtd != 0 ? kDrawModeDitherBit : 0U) |
           (dfe != 0 ? kDrawModeDisplayAreaBit : 0U) |
           (static_cast<std::uint32_t>(tpage) & kDrawModeTpageMask);
}

std::uint32_t TexWindowWord(const RECT* tw) noexcept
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

std::uint32_t CoordPairWord(std::uint32_t opcode, int x, int y, std::uint32_t mask,
                            unsigned shift) noexcept
{
    return opcode | ((static_cast<std::uint32_t>(y) & mask) << shift) |
           (static_cast<std::uint32_t>(x) & mask);
}

std::uint32_t* ClearOrderingTable(std::uint32_t* ot, int n, bool reverse) noexcept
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

std::uint32_t EncodeDrawEnvWords(const DRAWENV& env, std::uint32_t* out) noexcept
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

void SyncPendingStores()
{
    Draw_ExequeSync();
    s_pending_store_count = 0U;
}

std::size_t TransferBytes(const RECT& rect) noexcept
{
    const std::size_t pixels = static_cast<std::size_t>(std::max<int>(0, rect.w)) *
                               static_cast<std::size_t>(std::max<int>(0, rect.h));
    return ((pixels + 1U) & ~std::size_t{1U}) * sizeof(std::uint16_t);
}

bool OverlapsPendingStore(const RECT& rect, const std::uint32_t* data) noexcept
{
    const auto* p = reinterpret_cast<const std::uint8_t*>(data);
    const std::size_t bytes = TransferBytes(rect);
    for (std::size_t i = 0; i < s_pending_store_count; ++i)
    {
        const PendingStoreRange& r = s_pending_stores[i];
        if (p < r.ptr + r.bytes && r.ptr < p + bytes)
        {
            return true;
        }
    }
    return false;
}

std::uint32_t DispatchGp0StateOp(std::uint8_t code, std::uint32_t op)
{
    switch (code)
    {
    case kOpDrawMode:
    {
        constexpr unsigned kTexYShift = 4U;
        constexpr unsigned kSemiShift = 5U;
        constexpr unsigned kBppShift = 7U;
        constexpr unsigned kDitherShift = 9U;
        constexpr unsigned kDfeShift = 10U;
        constexpr unsigned kExtraVramShift = 11U;
        constexpr unsigned kFlipXShift = 12U;
        constexpr unsigned kFlipYShift = 13U;
        constexpr std::uint32_t kMask4 = 0xFU;
        constexpr std::uint32_t kMask2 = 0x3U;
        ParamDrawTexpageMode mode{};
        mode.tex_x = op & kMask4;
        mode.tex_y = (op >> kTexYShift) & 1U;
        mode.semi_transparency = (op >> kSemiShift) & kMask2;
        mode.bpp = (op >> kBppShift) & kMask2;
        mode.dither = (op >> kDitherShift) & 1U;
        mode.dfe = (op >> kDfeShift) & 1U;
        mode.tex_y_extra_vram = (op >> kExtraVramShift) & 1U;
        mode.tex_flip_x = (op >> kFlipXShift) & 1U;
        mode.tex_flip_y = (op >> kFlipYShift) & 1U;
        Draw_SetTexpageMode(&mode);
        return 1U;
    }
    case kOpTexWindow:
        Draw_SetTextureWindow(op & kTexWindow5Mask, (op >> kTexWindowMaskYShift) & kTexWindow5Mask,
                              (op >> kTexWindowOffXShift) & kTexWindow5Mask,
                              (op >> kTexWindowOffYShift) & kTexWindow5Mask);
        return 1U;
    case kOpAreaStart:
        Draw_SetAreaStart(static_cast<int>(op & kAreaCoordMask),
                          static_cast<int>((op >> kAreaYShift) & kAreaCoordMask));
        return 1U;
    case kOpAreaEnd:
        Draw_SetAreaEnd(static_cast<int>(op & kAreaCoordMask),
                        static_cast<int>((op >> kAreaYShift) & kAreaCoordMask));
        return 1U;
    case kOpDrawOffset:
        Draw_SetOffset(SignExtend11(op), SignExtend11(op >> kOffsetYShift));
        return 1U;
    case kOpMaskBit:
        Draw_SetMask((op & 1U) != 0U ? 1 : 0, (op & 2U) != 0U ? 1 : 0);
        return 1U;
    default:
        return 1U;
    }
}

std::uint32_t DispatchGp0Command(const std::uint32_t* words, std::uint32_t remaining)
{
    const std::uint32_t op = words[0];
    const auto code = static_cast<std::uint8_t>((op >> kOpcodeShift) & kByteMask);
    if (code >= kOpPrimMin && code < kOpPrimMax)
    {
        const int consumed = Draw_PushPrim(words, static_cast<int>(remaining));
        return consumed > 0 ? static_cast<std::uint32_t>(consumed) : 1U;
    }
    if (code == kOpNop || code == kOpClearCache)
    {
        return 1U;
    }
    constexpr std::uint32_t kFillRectWords = 3U;
    constexpr std::uint32_t kVramCopyWords = 4U;
    constexpr std::size_t kVramCopySizeWord = 3U;
    if (code == kOpFillRect && remaining >= kFillRectWords)
    {
        RECT rect{static_cast<std::int16_t>(words[1] & kHalfMask),
                  static_cast<std::int16_t>((words[1] >> kCoordHighShift) & kHalfMask),
                  static_cast<std::int16_t>(words[2] & kHalfMask),
                  static_cast<std::int16_t>((words[2] >> kCoordHighShift) & kHalfMask)};
        Draw_ClearImage(&rect, static_cast<std::uint8_t>(op & kByteMask),
                        static_cast<std::uint8_t>((op >> kColorGreenShift) & kByteMask),
                        static_cast<std::uint8_t>((op >> kColorBlueShift) & kByteMask));
        return kFillRectWords;
    }
    if (code == kOpVramCopy && remaining >= kVramCopyWords)
    {
        RECT rect{
            static_cast<std::int16_t>(words[1] & kHalfMask),
            static_cast<std::int16_t>((words[1] >> kCoordHighShift) & kHalfMask),
            static_cast<std::int16_t>(words[kVramCopySizeWord] & kHalfMask),
            static_cast<std::int16_t>((words[kVramCopySizeWord] >> kCoordHighShift) & kHalfMask)};
        const auto dst_x = static_cast<unsigned int>(words[2] & kHalfMask);
        const auto dst_y = static_cast<unsigned int>((words[2] >> kCoordHighShift) & kHalfMask);
        Draw_MoveImage(&rect, dst_x, dst_y);
        return kVramCopyWords;
    }
    return DispatchGp0StateOp(code, op);
}

void DispatchGp0Words(const std::uint32_t* words, std::uint32_t count)
{
    if (words == nullptr || count == 0U)
    {
        return;
    }
    if (s_gp0_observer != nullptr)
    {
        s_gp0_observer(words, count);
        return;
    }
    s_gpu_busy = true;
    std::uint32_t i = 0U;
    while (i < count)
    {
        i += DispatchGp0Command(words + i, count - i);
    }
}

void ApplyDisplayRanges(const DISPENV& env, int video_mode)
{
    const bool is_pal = video_mode == MODE_PAL;
    int h_start = (env.screen.x * kScreenHorizScale) + kScreenHorizBase;
    int v_start = env.screen.y + (is_pal ? kScreenVertPalBase : kScreenVertNtscBase);
    int h_end =
        h_start + (env.screen.w != 0 ? (env.screen.w * kScreenHorizScale) : kScreenHorizDefault);
    int v_end = v_start + (env.screen.h != 0 ? env.screen.h : kScreenVertDefault);
    h_start = std::clamp(h_start, kScreenHorizMin, kScreenHorizMax);
    h_end = std::clamp(h_end, h_start + kScreenHorizMinSpan, kScreenHorizMax);
    const int v_max = is_pal ? kScreenVertPalMax : kScreenVertNtscMax;
    v_start = std::clamp(v_start, kScreenVertNtscBase, v_max);
    v_end = std::clamp(v_end, v_start + 2, v_max + 2);
    Draw_DisplayHorizontalRange(static_cast<unsigned int>(h_start),
                                static_cast<unsigned int>(h_end));
    Draw_DisplayVerticalRange(static_cast<unsigned int>(v_start), static_cast<unsigned int>(v_end));
}

DisplayMode BuildDisplayMode(const DISPENV& env, int video_mode) noexcept
{
    DisplayMode mode{};
    mode.pal = (video_mode == MODE_PAL) ? 1U : 0U;
    mode.rgb24 = env.isrgb24 != 0 ? 1U : 0U;
    mode.interlaced = env.isinter != 0 ? 1U : 0U;
    constexpr unsigned int kHorizRes640 = 3U;
    if (env.disp.w > kDispWidth560)
    {
        mode.horizontal_resolution = kHorizRes640;
    }
    else if (env.disp.w > kDispWidth400)
    {
        mode.horizontal_resolution = 2U;
    }
    else if (env.disp.w > kDispWidth352)
    {
        mode.horizontal_resolution_384 = 1U;
    }
    else if (env.disp.w > kDispWidth280)
    {
        mode.horizontal_resolution = 1U;
    }
    const int field_h = (video_mode == MODE_PAL) ? kPalDitherFieldLines : kNtscDitherFieldLines;
    if (env.disp.h > field_h)
    {
        mode.vertical_resolution = 1U;
        mode.interlaced = 1U;
    }
    return mode;
}

}

namespace psx
{
void SetGp0PacketObserver(Gp0PacketObserverFn observer) noexcept
{
    s_gp0_observer = observer;
}
}

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    int ResetGraph(int mode)
    {
        Draw_FlushBuffer();
        SyncPendingStores();
        s_gpu_busy = false;
        const int kind = mode & kResetModeMask;
        if (kind == 0 || kind == kResetModeQuick || kind == kResetModeAlt)
        {
            s_draw_env = {};
            s_disp_env = {};
            Draw_Reset();
        }
        return 0;
    }

    int SetGraphDebug(int level)
    {
        const int prev = s_graph_debug;
        s_graph_debug = level;
        return prev;
    }

    int GetGraphType(void)
    {
        return 0;
    }

    int GetGraphDebug(void)
    {
        return s_graph_debug;
    }

    int GetODE(void)
    {
        return 0;
    }

    void SetDispMask(int mask)
    {
        if (mask == 0)
        {
            s_disp_env = {};
        }
        Draw_DisplayEnable(mask != 0 ? 1U : 0U);
    }

    int ClearImage(RECT* rect, std::uint8_t r, std::uint8_t g, std::uint8_t b)
    {
        if (rect == nullptr)
        {
            return -1;
        }
        RECT clamped = *rect;
        clamped.w = static_cast<std::int16_t>(std::clamp<int>(clamped.w, 0, kVramWidth - 1));
        clamped.h = static_cast<std::int16_t>(std::clamp<int>(clamped.h, 0, kVramHeight - 1));
        Draw_ClearImage(&clamped, r, g, b);
        return 0;
    }

    int ClearImage2(RECT* rect, std::uint8_t r, std::uint8_t g, std::uint8_t b)
    {
        return ClearImage(rect, r, g, b);
    }

    int LoadImage(RECT* rect, std::uint32_t* p)
    {
        if (rect == nullptr || p == nullptr)
        {
            return -1;
        }
        Draw_FlushBuffer();
        if (OverlapsPendingStore(*rect, p))
        {
            SyncPendingStores();
        }
        Draw_LoadImage(rect, p);
        return 0;
    }

    int StoreImage(RECT* rect, std::uint32_t* p)
    {
        if (rect == nullptr || p == nullptr)
        {
            return -1;
        }
        Draw_FlushBuffer();
        if (s_pending_store_count == s_pending_stores.size())
        {
            SyncPendingStores();
        }
        Draw_StoreImage(rect, p);
        s_pending_stores[s_pending_store_count++] = {reinterpret_cast<const std::uint8_t*>(p),
                                                     TransferBytes(*rect)};
        if (!s_gpu_busy)
        {
            SyncPendingStores();
        }
        return 0;
    }

    int MoveImage(RECT* rect, int x, int y)
    {
        if (rect == nullptr || rect->w <= 0 || rect->h <= 0)
        {
            return -1;
        }
        Draw_MoveImage(rect, static_cast<unsigned int>(x), static_cast<unsigned int>(y));
        return 0;
    }

    std::uint32_t* ClearOTag(std::uint32_t* ot, int n)
    {
        return ClearOrderingTable(ot, n, false);
    }

    std::uint32_t* ClearOTagR(std::uint32_t* ot, int n)
    {
        return ClearOrderingTable(ot, n, true);
    }

    void DrawPrim(void* p)
    {
        if (p == nullptr)
        {
            return;
        }
        const std::uint32_t* words = GpuWords(p);
        const std::uint32_t len = words[0] >> kGpuLenShift;
        DispatchGp0Words(words + 1, len);
    }

    void DrawOTag(std::uint32_t* p)
    {
        if (p == nullptr)
        {
            return;
        }
        for (std::uint32_t n = 0; p != nullptr && n < kMaxPackets; ++n)
        {
            const std::uint32_t tag = p[0];
            const std::uint32_t len = tag >> kGpuLenShift;
            if (len > 0U)
            {
                DispatchGp0Words(p + 1, len);
            }
            const std::uint32_t next = tag & kGpuTermAddr;
            if (next == kGpuTermAddr)
            {
                break;
            }
            p = static_cast<std::uint32_t*>(GpuDecodeAddr24(next));
        }
    }

    void DrawOTag2(std::uint32_t* p)
    {
        DrawOTag(p);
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

    void TermPrim(void* p)
    {
        GpuSetAddr(p, kGpuTermAddr);
    }

    int DrawSync(int mode)
    {
        Draw_FlushBuffer();
        SyncPendingStores();
        s_gpu_busy = false;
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
        if (env == nullptr)
        {
            return nullptr;
        }
        constexpr std::size_t kMaxDrawEnvWords = 9U;
        std::array<std::uint32_t, kMaxDrawEnvWords> words{};
        const std::uint32_t count = EncodeDrawEnvWords(*env, words.data());
        DispatchGp0Words(words.data(), count);
        s_draw_env = *env;
        return env;
    }

    DISPENV* PutDispEnv(DISPENV* env)
    {
        if (env == nullptr)
        {
            return nullptr;
        }
        Draw_FlushBuffer();
        const int video_mode = static_cast<int>(GetVideoMode());
        Draw_DisplayArea(static_cast<unsigned int>(env->disp.x) & kAreaCoordMask,
                         static_cast<unsigned int>(env->disp.y) & kAreaCoordMask);
        ApplyDisplayRanges(*env, video_mode);
        DisplayMode mode = BuildDisplayMode(*env, video_mode);
        Draw_SetDisplayMode(&mode);
        s_disp_env = *env;
        return env;
    }

    DRAWENV* GetDrawEnv(DRAWENV* env)
    {
        if (env != nullptr)
        {
            *env = s_draw_env;
        }
        return env;
    }

    DISPENV* GetDispEnv(DISPENV* env)
    {
        if (env != nullptr)
        {
            *env = s_disp_env;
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
        const int max_h = GetVideoMode() == MODE_PAL ? kPalDitherFieldLines : kNtscDitherFieldLines;
        env->dfe = h <= max_h ? 1 : 0;
        env->isbg = 0;
        env->r0 = env->g0 = env->b0 = 0;
        return env;
    }

    DISPENV* SetDefDispEnv(DISPENV* env, int x, int y, int w, int h)
    {
        env->disp = {static_cast<std::int16_t>(x), static_cast<std::int16_t>(y),
                     static_cast<std::int16_t>(w), static_cast<std::int16_t>(h)};
        env->screen = {};
        env->isinter = 0;
        env->isrgb24 = 0;
        env->pad0 = 0;
        env->pad1 = 0;
        return env;
    }

    std::uint16_t GetTPage(int tp, int abr, int x, int y)
    {
        return getTPage(tp, abr, x, y);
    }

    std::uint16_t GetClut(int x, int y)
    {
        return getClut(x, y);
    }

    std::uint16_t LoadTPage(std::uint32_t* pix, int tp, int abr, int x, int y, int w, int h)
    {
        RECT rect{static_cast<std::int16_t>(x), static_cast<std::int16_t>(y),
                  static_cast<std::int16_t>(w), static_cast<std::int16_t>(h)};
        if (tp == 0)
        {
            rect.w = static_cast<std::int16_t>(w / kTPage4BppDiv);
        }
        else if (tp == 1)
        {
            rect.w = static_cast<std::int16_t>(w / 2);
        }
        LoadImage(&rect, pix);
        return GetTPage(tp, abr, x, y);
    }

    std::uint16_t LoadClut(std::uint32_t* clut, int x, int y)
    {
        RECT rect{static_cast<std::int16_t>(x), static_cast<std::int16_t>(y), kClut256Width, 1};
        LoadImage(&rect, clut);
        return GetClut(x, y);
    }

    std::uint16_t LoadClut2(std::uint32_t* clut, int x, int y)
    {
        RECT rect{static_cast<std::int16_t>(x), static_cast<std::int16_t>(y), kClut16Width, 1};
        LoadImage(&rect, clut);
        return GetClut(x, y);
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

    void SetDrawOffset(DR_OFFSET* p, std::uint16_t* ofs)
    {
        GpuSetLen(p, 2);
        GpuWords(p)[1] =
            CoordPairWord(kGp0DrawOffset, ofs[0], ofs[1], kOffsetCoordMask, kOffsetYShift);
        GpuWords(p)[2] = 0;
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

    void SetDrawLoad(DR_LOAD* p, RECT* rect)
    {
        const int words = ((rect->w * rect->h) + 1) / 2;
        const int len =
            (words >= 0 && words <= kMaxDrawLoadWords) ? (words + kDrawLoadHeaderWords) : 0;
        GpuSetLen(p, static_cast<std::uint32_t>(len));
        p->code[0] = kGp0LoadImage;
        p->code[1] = PackXY(rect->x, rect->y);
        p->code[2] = PackXY(rect->w, rect->h);
        if (len > 0)
        {
            GpuWords(p)[len] = kGp0ClearCache;
        }
    }

    void SetDrawStp(DR_STP* p, int pbw)
    {
        GpuSetLen(p, 2);
        GpuWords(p)[1] = kGp0MaskBit | (pbw != 0 ? 1U : 0U);
        GpuWords(p)[2] = 0;
    }
}
// NOLINTEND(readability-identifier-naming)
