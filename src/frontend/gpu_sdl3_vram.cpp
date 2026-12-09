#include "psx/address_space.h"
#include "psx/psyq/libgpu.h"

#include "core/hash.h"
#include "core/log.h"
#include "gpu_sdl3_internal.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <span>
#include <utility>
#include <vector>

namespace psx
{
namespace gpu_detail
{
namespace
{
GpuTextureHandle CreateVramTexture(unsigned width, unsigned height, SDL_GPUTextureUsageFlags usage)
{
    SDL_GPUDevice* dev = ActiveGpu().device.get();
    const SDL_GPUTextureCreateInfo info{
        .type = SDL_GPU_TEXTURETYPE_2D,
        .format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
        .usage = usage,
        .width = width,
        .height = height,
        .layer_count_or_depth = 1,
        .num_levels = 1,
        .sample_count = SDL_GPU_SAMPLECOUNT_1,
        .props = 0,
    };
    return {dev, SDL_CreateGPUTexture(dev, &info)};
}

GpuSamplerHandle CreateClampedSampler(SDL_GPUFilter filter)
{
    SDL_GPUDevice* dev = ActiveGpu().device.get();
    const SDL_GPUSamplerCreateInfo sampler_info{
        .min_filter = filter,
        .mag_filter = filter,
        .mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST,
        .address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE,
        .address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE,
        .address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE,
        .mip_lod_bias = 0.0F,
        .max_anisotropy = 1.0F,
        .compare_op = SDL_GPU_COMPAREOP_NEVER,
        .min_lod = 0.0F,
        .max_lod = 0.0F,
        .enable_anisotropy = false,
        .enable_compare = false,
        .padding1 = 0,
        .padding2 = 0,
        .props = 0,
    };
    return {dev, SDL_CreateGPUSampler(dev, &sampler_info)};
}

bool CreateVramAndSampler()
{
    const SDL_GPUTextureUsageFlags rw_usage =
        SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
    ActiveGpu().vram_1x = CreateVramTexture(kVramWidth, kVramHeight, rw_usage);
    ActiveGpu().vram_sample =
        CreateVramTexture(kVramWidth, kVramHeight, SDL_GPU_TEXTUREUSAGE_SAMPLER);
    ActiveGpu().sampler = CreateClampedSampler(SDL_GPU_FILTER_NEAREST);
    ActiveGpu().linear_sampler = CreateClampedSampler(SDL_GPU_FILTER_LINEAR);
    ActiveGpu().rgb24_shadow.assign(kVramPixels, 0U);
    ActiveGpu().rgb24_shadow_valid = true;
    ClearUploadCache();
    return ActiveGpu().vram_1x && ActiveGpu().vram_sample && ActiveGpu().sampler &&
           ActiveGpu().linear_sampler;
}

unsigned ClampInternalRes(unsigned requested)
{
    unsigned scale = std::clamp(requested, 1U, kMaxInternalRes);
    while (scale > 1U && static_cast<unsigned>(kVramWidth) * scale > kMaxTextureDim)
    {
        --scale;
    }
    return scale;
}

unsigned ResolveTargetInternalRes()
{
    if (ActiveGpu().pending_internal_res == PSYZ_INTERNAL_RES_AUTO)
    {
        const int denom = std::max(1, ActiveGpu().disp_h);
        const auto auto_scale = static_cast<unsigned>(std::max(1, ActiveGpu().win_h / denom));
        return ClampInternalRes(std::min(auto_scale, kAutoInternalResMax));
    }
    return ClampInternalRes(ActiveGpu().pending_internal_res);
}

void UpdateRgb24ShadowFill(const SDL_Rect& area, std::uint16_t word)
{
    if (!ActiveGpu().rgb24_shadow_valid || ActiveGpu().rgb24_shadow.size() != kVramPixels)
    {
        return;
    }
    for (int y = area.y; y < area.y + area.h; ++y)
    {
        auto* row =
            ActiveGpu().rgb24_shadow.data() + (static_cast<std::size_t>(y) * kVramWidth) + area.x;
        std::fill_n(row, area.w, word);
    }
}

void UpdateRgb24ShadowLoad(const RECT& rect, const SDL_Rect& area, const std::uint16_t* src)
{
    if (!ActiveGpu().rgb24_shadow_valid || ActiveGpu().rgb24_shadow.size() != kVramPixels)
    {
        return;
    }
    for (int row = 0; row < area.h; ++row)
    {
        const std::size_t dst_y = static_cast<std::size_t>(area.y) + static_cast<std::size_t>(row);
        const std::size_t src_y =
            static_cast<std::size_t>(area.y - rect.y) + static_cast<std::size_t>(row);
        const auto src_x = static_cast<std::size_t>(area.x - rect.x);
        std::memcpy(ActiveGpu().rgb24_shadow.data() + (dst_y * kVramWidth) + area.x,
                    src + (src_y * static_cast<std::size_t>(rect.w)) + src_x,
                    static_cast<std::size_t>(area.w) * sizeof(std::uint16_t));
    }
}

void UpdateRgb24ShadowMove(const SDL_Rect& src_r, int dst_x, int dst_y)
{
    if (!ActiveGpu().rgb24_shadow_valid || ActiveGpu().rgb24_shadow.size() != kVramPixels)
    {
        return;
    }
    const bool reverse_y = dst_y > src_r.y && dst_y < src_r.y + src_r.h;
    const std::size_t row_bytes = static_cast<std::size_t>(src_r.w) * sizeof(std::uint16_t);
    for (int i = 0; i < src_r.h; ++i)
    {
        const int row = reverse_y ? (src_r.h - 1 - i) : i;
        const auto sy = static_cast<std::size_t>(src_r.y) + static_cast<std::size_t>(row);
        const auto dy = static_cast<std::size_t>(dst_y) + static_cast<std::size_t>(row);
        std::memmove(ActiveGpu().rgb24_shadow.data() + (dy * kVramWidth) + dst_x,
                     ActiveGpu().rgb24_shadow.data() + (sy * kVramWidth) + src_r.x, row_bytes);
    }
}

void UnpackRgb24ShadowToRgba(std::uint8_t* dst)
{
    const auto width_u = static_cast<std::size_t>(ActiveGpu().disp_w);
    const auto height_u = static_cast<std::size_t>(ActiveGpu().disp_h);
    std::memset(dst, 0, width_u * height_u * kRgbaBytesPerPixel);
    if (ActiveGpu().disp_x < 0 || ActiveGpu().disp_x >= kVramWidth ||
        ActiveGpu().disp_y >= kVramHeight || ActiveGpu().disp_y <= -ActiveGpu().disp_h)
    {
        return;
    }
    const int words = std::min(((ActiveGpu().disp_w * kRgb24BytesPerPixel) + 1) / 2,
                               kVramWidth - ActiveGpu().disp_x);
    const int first = ActiveGpu().disp_y < 0 ? -ActiveGpu().disp_y : 0;
    const int last = std::min(ActiveGpu().disp_h, kVramHeight - ActiveGpu().disp_y);
    const std::size_t row_bytes =
        std::min(static_cast<std::size_t>(words) * 2U, width_u * kRgb24BytesPerPixel);
    for (int row = first; row < last; ++row)
    {
        const auto* src_words = ActiveGpu().rgb24_shadow.data() +
                                (static_cast<std::size_t>(ActiveGpu().disp_y + row) * kVramWidth) +
                                ActiveGpu().disp_x;
        const auto* src_bytes = reinterpret_cast<const std::uint8_t*>(src_words);
        auto* out_row = dst + (static_cast<std::size_t>(row) * width_u * kRgbaBytesPerPixel);
        const std::size_t pixels = row_bytes / kRgb24BytesPerPixel;
        for (std::size_t p = 0; p < pixels; ++p)
        {
            out_row[(p * kRgbaBytesPerPixel) + 0U] = src_bytes[(p * kRgb24BytesPerPixel) + 0U];
            out_row[(p * kRgbaBytesPerPixel) + 1U] = src_bytes[(p * kRgb24BytesPerPixel) + 1U];
            out_row[(p * kRgbaBytesPerPixel) + 2U] = src_bytes[(p * kRgb24BytesPerPixel) + 2U];
            out_row[(p * kRgbaBytesPerPixel) + kAlphaChannel] = kOpaqueAlpha;
        }
    }
}

bool StageRgb24Pixels(Uint32& offset)
{
    const std::size_t count =
        static_cast<std::size_t>(ActiveGpu().disp_w) * static_cast<std::size_t>(ActiveGpu().disp_h);
    const auto bytes = static_cast<Uint32>(count * kRgbaBytesPerPixel);
    if (!ActiveGpu().rgb24_shadow_valid || ActiveGpu().rgb24_shadow.size() != kVramPixels)
    {
        ActiveGpu().rgb24_shadow.assign(kVramPixels, 0U);
        ActiveGpu().rgb24_shadow_valid = true;
    }
    auto* mapped = MapUploadTransfer(bytes, offset);
    if (mapped == nullptr)
    {
        return false;
    }
    UnpackRgb24ShadowToRgba(mapped);
    SDL_UnmapGPUTransferBuffer(ActiveGpu().device.get(), ActiveGpu().upload_transfer.Get());
    return true;
}

void EnsureRgb24Texture(unsigned w, unsigned h)
{
    if (ActiveGpu().rgb24_tex && ActiveGpu().rgb24_tex_w == w && ActiveGpu().rgb24_tex_h == h)
    {
        return;
    }
    if (ActiveGpu().rgb24_tex)
    {
        SubmitCmdAndWait();
        SDL_WaitForGPUIdle(ActiveGpu().device.get());
        ActiveGpu().rgb24_tex.Reset();
    }
    ActiveGpu().rgb24_tex = CreateVramTexture(w, h, SDL_GPU_TEXTUREUSAGE_SAMPLER);
    ActiveGpu().rgb24_tex_w = ActiveGpu().rgb24_tex ? w : 0U;
    ActiveGpu().rgb24_tex_h = ActiveGpu().rgb24_tex ? h : 0U;
    ActiveGpu().rgb24_dirty = true;
}

void ConvertRgb5551QuadSwar(const std::uint16_t* src, std::uint8_t* dst) noexcept
{
    constexpr std::size_t kSwarHalfBytes = 8U;
    constexpr std::uint64_t kMask5 = 0x001F001F001F001FULL;
    constexpr std::uint64_t kMask3 = 0x0007000700070007ULL;
    constexpr std::uint64_t kMask1 = 0x0001000100010001ULL;
    constexpr std::uint64_t kMask16 = 0xFFFFULL;
    constexpr std::uint64_t kAlphaMul = 0xFFULL;
    constexpr unsigned kShiftG = 5U;
    constexpr unsigned kShiftB = 10U;
    constexpr unsigned kShiftA = 15U;
    constexpr unsigned kExpandHi = 3U;
    constexpr unsigned kExpandLo = 2U;
    constexpr unsigned kWordShift = 32U;

    std::uint64_t w = 0U;
    std::memcpy(&w, src, sizeof(w));
    const std::uint64_t r5 = w & kMask5;
    const std::uint64_t g5 = (w >> kShiftG) & kMask5;
    const std::uint64_t b5 = (w >> kShiftB) & kMask5;
    const std::uint64_t a8 = ((w >> kShiftA) & kMask1) * kAlphaMul;
    const std::uint64_t r8 = (r5 << kExpandHi) | ((r5 >> kExpandLo) & kMask3);
    const std::uint64_t g8 = (g5 << kExpandHi) | ((g5 >> kExpandLo) & kMask3);
    const std::uint64_t b8 = (b5 << kExpandHi) | ((b5 >> kExpandLo) & kMask3);
    const std::uint64_t rg = r8 | (g8 << kByteShift);
    const std::uint64_t ba = b8 | (a8 << kByteShift);

    const std::uint64_t p0 = (rg & kMask16) | ((ba & kMask16) << kHalfWordShift);
    const std::uint64_t p1 =
        ((rg >> kHalfWordShift) & kMask16) | (((ba >> kHalfWordShift) & kMask16) << kHalfWordShift);
    const std::uint64_t out01 = p0 | (p1 << kWordShift);

    const std::uint64_t rg_hi = rg >> kWordShift;
    const std::uint64_t ba_hi = ba >> kWordShift;
    const std::uint64_t p2 = (rg_hi & kMask16) | ((ba_hi & kMask16) << kHalfWordShift);
    const std::uint64_t p3 = ((rg_hi >> kHalfWordShift) & kMask16) |
                             (((ba_hi >> kHalfWordShift) & kMask16) << kHalfWordShift);
    const std::uint64_t out23 = p2 | (p3 << kWordShift);

    std::memcpy(dst, &out01, sizeof(out01));
    std::memcpy(dst + kSwarHalfBytes, &out23, sizeof(out23));
}

}

void ConvertRgb5551ToRgba(const std::uint16_t* src, std::uint8_t* dst, std::size_t pixels)
{
    constexpr std::size_t kSwarPixels = 4U;
    constexpr std::size_t kSwarOutBytes = 16U;
    constexpr unsigned kShiftG = 5U;
    constexpr unsigned kShiftB = 10U;
    constexpr unsigned kExpandHi = 3U;
    constexpr unsigned kExpandLo = 2U;

    std::size_t i = 0;
    for (; i + kSwarPixels <= pixels; i += kSwarPixels)
    {
        ConvertRgb5551QuadSwar(src + i, dst);
        dst += kSwarOutBytes;
    }

    for (; i < pixels; ++i)
    {
        const std::uint16_t v = src[i];
        const unsigned r5 = v & kChannel5Max;
        const unsigned g5 = (v >> kShiftG) & kChannel5Max;
        const unsigned b5 = (v >> kShiftB) & kChannel5Max;
        dst[0] = static_cast<std::uint8_t>((r5 << kExpandHi) | (r5 >> kExpandLo));
        dst[1] = static_cast<std::uint8_t>((g5 << kExpandHi) | (g5 >> kExpandLo));
        dst[2] = static_cast<std::uint8_t>((b5 << kExpandHi) | (b5 >> kExpandLo));
        dst[kAlphaChannel] = (v & kStpMask) != 0 ? kOpaqueAlpha : 0U;
        dst += kRgbaBytesPerPixel;
    }
}

void ConvertRgbaToRgb5551(const std::uint8_t* src, std::uint16_t* dst, std::size_t pixels)
{
    constexpr unsigned kShiftG = 5U;
    constexpr unsigned kShiftB = 10U;
    for (std::size_t i = 0; i < pixels; ++i)
    {
        auto v = static_cast<std::uint16_t>(Color8To5(src[0]));
        v = static_cast<std::uint16_t>(v | (Color8To5(src[1]) << kShiftG));
        v = static_cast<std::uint16_t>(v | (Color8To5(src[2]) << kShiftB));
        if (src[kAlphaChannel] >= kAlphaThreshold)
        {
            v = static_cast<std::uint16_t>(v | kStpMask);
        }
        dst[i] = v;
        src += kRgbaBytesPerPixel;
    }
}

bool Rgb24Overlaps(const SDL_Rect& r)
{
    if (!ActiveGpu().display_rgb24 || r.w <= 0 || r.h <= 0)
    {
        return false;
    }
    const int words = ((ActiveGpu().disp_w * kRgb24BytesPerPixel) + 1) / 2;
    const SDL_Rect rgb_rect{ActiveGpu().disp_x, ActiveGpu().disp_y,
                            std::min(words, kVramWidth - ActiveGpu().disp_x), ActiveGpu().disp_h};
    return RectsIntersect(rgb_rect, r);
}

void InvalidateUploadCache(const SDL_Rect& dirty) noexcept
{
    for (VramUploadEntry& entry : ActiveGpu().upload_cache)
    {
        if (entry.valid && RectsIntersect(entry.rect, dirty))
        {
            entry.valid = false;
        }
    }
}

bool LookupUploadCache(const SDL_Rect& area, std::uint64_t hash) noexcept
{
    for (VramUploadEntry& entry : ActiveGpu().upload_cache)
    {
        if (entry.valid && entry.hash == hash && entry.rect.x == area.x && entry.rect.y == area.y &&
            entry.rect.w == area.w && entry.rect.h == area.h)
        {
            entry.last_used = ++ActiveGpu().upload_cache_clock;
            return true;
        }
    }
    return false;
}

void RecordUploadCache(const SDL_Rect& area, std::uint64_t hash) noexcept
{
    VramUploadEntry* victim = ActiveGpu().upload_cache.data();
    for (VramUploadEntry& entry : ActiveGpu().upload_cache)
    {
        if (!entry.valid)
        {
            victim = &entry;
            break;
        }
        if (entry.last_used < victim->last_used)
        {
            victim = &entry;
        }
    }
    victim->rect = area;
    victim->hash = hash;
    victim->last_used = ++ActiveGpu().upload_cache_clock;
    victim->valid = true;
}

void ClearUploadCache()
{
    for (VramUploadEntry& entry : ActiveGpu().upload_cache)
    {
        entry.valid = false;
    }
    ActiveGpu().upload_cache_clock = 0U;
}

void MarkVramDirty(const SDL_Rect& rect)
{
    const SDL_Rect clamped = ClampToVram(rect);
    if (clamped.w <= 0 || clamped.h <= 0)
    {
        return;
    }
    InvalidateUploadCache(clamped);
    if (Rgb24Overlaps(clamped))
    {
        ActiveGpu().rgb24_dirty = true;
    }
    ActiveGpu().vram_dirty = UnionRect(ActiveGpu().vram_dirty, clamped);
}

bool CreateBuffersAndTextures()
{
    if (!CreateVramAndSampler())
    {
        return false;
    }
    SDL_GPUDevice* dev = ActiveGpu().device.get();
    const SDL_GPUBufferCreateInfo vb_info{SDL_GPU_BUFFERUSAGE_VERTEX,
                                          static_cast<Uint32>(kMaxVertices * sizeof(GpuVertex)), 0};
    const SDL_GPUBufferCreateInfo ib_info{
        SDL_GPU_BUFFERUSAGE_INDEX, static_cast<Uint32>(kMaxIndices * sizeof(std::uint16_t)), 0};
    const SDL_GPUBufferCreateInfo cb_info{
        SDL_GPU_BUFFERUSAGE_VERTEX, static_cast<Uint32>(kQuadVertices * sizeof(ClearVertex)), 0};
    ActiveGpu().vbuf.Reset(dev, SDL_CreateGPUBuffer(dev, &vb_info));
    ActiveGpu().ibuf.Reset(dev, SDL_CreateGPUBuffer(dev, &ib_info));
    ActiveGpu().clear_vbuf.Reset(dev, SDL_CreateGPUBuffer(dev, &cb_info));

    const SDL_GPUTransferBufferCreateInfo vtx_tb{
        SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD,
        static_cast<Uint32>((kMaxVertices * sizeof(GpuVertex)) +
                            (kMaxIndices * sizeof(std::uint16_t))),
        0};
    const SDL_GPUTransferBufferCreateInfo up_tb{SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, kVramBytes, 0};
    const SDL_GPUTransferBufferCreateInfo dn_tb{SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD, kVramBytes,
                                                0};
    ActiveGpu().vtx_transfer.Reset(dev, SDL_CreateGPUTransferBuffer(dev, &vtx_tb));
    ActiveGpu().upload_transfer.Reset(dev, SDL_CreateGPUTransferBuffer(dev, &up_tb));
    ActiveGpu().download_transfer.Reset(dev, SDL_CreateGPUTransferBuffer(dev, &dn_tb));

    return ActiveGpu().vbuf && ActiveGpu().ibuf && ActiveGpu().clear_vbuf &&
           ActiveGpu().vtx_transfer && ActiveGpu().upload_transfer && ActiveGpu().download_transfer;
}

bool EnsureDstNx()
{
    if (ActiveGpu().internal_res <= 1U)
    {
        return false;
    }
    if (ActiveGpu().dst_nx)
    {
        return true;
    }
    const unsigned w = static_cast<unsigned>(kVramWidth) * ActiveGpu().internal_res;
    const unsigned h = static_cast<unsigned>(kVramHeight) * ActiveGpu().internal_res;
    ActiveGpu().dst_nx = CreateVramTexture(w, h, SDL_GPU_TEXTUREUSAGE_SAMPLER);
    return static_cast<bool>(ActiveGpu().dst_nx);
}

void ReleaseWideTargets()
{
    ActiveGpu().wide_target.Reset();
    ActiveGpu().wide_dst.Reset();
    ActiveGpu().wide_target_w = 0U;
    ActiveGpu().wide_target_h = 0U;
}

void ReleaseScaledTargets()
{
    ActiveGpu().display_nx.Reset();
    ActiveGpu().dst_nx.Reset();
    ReleaseWideTargets();
}

int WideLogicalWidth() noexcept
{
    return kWideBaseWidth + (2 * ActiveGpu().widescreen_extra_cols);
}

bool IsMainDisplayScissor(const SDL_Rect& sc) noexcept
{
    return sc.w > 0 && sc.h > 0 && sc.x >= 0 && (sc.x + sc.w) <= kWideBaseWidth && sc.y >= 0 &&
           (sc.y + sc.h) <= kWideBaseHeight;
}

bool IsFullWidthMainDisplayScissor(const SDL_Rect& sc) noexcept
{
    return IsMainDisplayScissor(sc) && sc.x == 0 && sc.w == kWideBaseWidth;
}

SDL_Rect WideScissorRect(const SDL_Rect& sc, int extra_cols) noexcept
{
    if (sc.w <= 0 || sc.h <= 0)
    {
        return {0, 0, 0, 0};
    }
    if (sc.x == 0 && sc.w == kWideBaseWidth)
    {
        return {0, sc.y, kWideBaseWidth + (2 * extra_cols), sc.h};
    }
    return {sc.x + extra_cols, sc.y, sc.w, sc.h};
}

SDL_Rect ClampToWide(const SDL_Rect& r) noexcept
{
    const int max_w = WideLogicalWidth();
    const int x0 = std::clamp(r.x, 0, max_w);
    const int y0 = std::clamp(r.y, 0, kWideBaseHeight);
    const int x1 = std::clamp(r.x + r.w, x0, max_w);
    const int y1 = std::clamp(r.y + r.h, y0, kWideBaseHeight);
    return {x0, y0, x1 - x0, y1 - y0};
}

void SyncVramDisplayBuffersToWide()
{
    if (!ActiveGpu().wide_target || !ActiveGpu().vram_1x || ActiveGpu().widescreen_extra_cols <= 0)
    {
        return;
    }
    FillTargetRect(ActiveGpu().wide_target.Get(), ActiveGpu().wide_target_w,
                   ActiveGpu().wide_target_h,
                   {0, 0, static_cast<int>(ActiveGpu().wide_target_w),
                    static_cast<int>(ActiveGpu().wide_target_h)},
                   0, 0, 0);
    const SDL_Rect src{0, 0, kWideBaseWidth, kWideBaseHeight};
    const SDL_Rect dst =
        ScaleRect({ActiveGpu().widescreen_extra_cols, 0, kWideBaseWidth, kWideBaseHeight},
                  ActiveGpu().internal_res);
    BlitTexture(ActiveGpu().vram_1x.Get(), src, ActiveGpu().wide_target.Get(), dst, false);
}

bool EnsureWideTarget()
{
    if (ActiveGpu().widescreen_extra_cols <= 0 || !ActiveGpu().device || !ActiveGpu().init_ok)
    {
        return false;
    }
    const unsigned w = static_cast<unsigned>(WideLogicalWidth()) * ActiveGpu().internal_res;
    const unsigned h = static_cast<unsigned>(kWideBaseHeight) * ActiveGpu().internal_res;
    if (w == 0U || h == 0U || w > kMaxTextureDim || h > kMaxTextureDim)
    {
        return false;
    }
    if (ActiveGpu().wide_target && ActiveGpu().wide_target_w == w && ActiveGpu().wide_target_h == h)
    {
        return true;
    }
    if (ActiveGpu().wide_target || ActiveGpu().wide_dst)
    {
        SubmitCmdAndWait();
        SDL_WaitForGPUIdle(ActiveGpu().device.get());
        ReleaseWideTargets();
    }
    ActiveGpu().wide_target =
        CreateVramTexture(w, h, SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER);
    if (!ActiveGpu().wide_target)
    {
        return false;
    }
    ActiveGpu().wide_target_w = w;
    ActiveGpu().wide_target_h = h;
    SyncVramDisplayBuffersToWide();
    return true;
}

bool EnsureWideDst()
{
    if (!ActiveGpu().wide_target || ActiveGpu().wide_target_w == 0U ||
        ActiveGpu().wide_target_h == 0U)
    {
        return false;
    }
    if (ActiveGpu().wide_dst)
    {
        return true;
    }
    ActiveGpu().wide_dst = CreateVramTexture(ActiveGpu().wide_target_w, ActiveGpu().wide_target_h,
                                             SDL_GPU_TEXTUREUSAGE_SAMPLER);
    return static_cast<bool>(ActiveGpu().wide_dst);
}

void BlitTexture(SDL_GPUTexture* src, const SDL_Rect& s, SDL_GPUTexture* dst, const SDL_Rect& d,
                 bool clear, bool linear)
{
    SDL_GPUCommandBuffer* cmd = AcquireCmd();
    if (cmd == nullptr || s.w <= 0 || s.h <= 0 || d.w <= 0 || d.h <= 0)
    {
        return;
    }
    SDL_GPUBlitInfo blit{};
    blit.source = {src,
                   0,
                   0,
                   static_cast<Uint32>(s.x),
                   static_cast<Uint32>(s.y),
                   static_cast<Uint32>(s.w),
                   static_cast<Uint32>(s.h)};
    blit.destination = {dst,
                        0,
                        0,
                        static_cast<Uint32>(d.x),
                        static_cast<Uint32>(d.y),
                        static_cast<Uint32>(d.w),
                        static_cast<Uint32>(d.h)};
    blit.load_op = clear ? SDL_GPU_LOADOP_CLEAR : SDL_GPU_LOADOP_LOAD;
    blit.clear_color = {0.0F, 0.0F, 0.0F, 1.0F};
    blit.filter = linear ? SDL_GPU_FILTER_LINEAR : SDL_GPU_FILTER_NEAREST;
    SDL_BlitGPUTexture(cmd, &blit);
}

void ApplyPendingInternalRes()
{
    if (!ActiveGpu().device || !ActiveGpu().init_ok)
    {
        return;
    }
    const unsigned next = ResolveTargetInternalRes();
    if (next == ActiveGpu().internal_res)
    {
        return;
    }
    Draw_FlushBuffer();
    SubmitCmdAndWait();
    SDL_WaitForGPUIdle(ActiveGpu().device.get());
    ReleaseScaledTargets();
    if (next > 1U)
    {
        const unsigned w = static_cast<unsigned>(kVramWidth) * next;
        const unsigned h = static_cast<unsigned>(kVramHeight) * next;
        ActiveGpu().display_nx = CreateVramTexture(
            w, h, SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER);
        if (!ActiveGpu().display_nx)
        {
            ReleaseScaledTargets();
            ActiveGpu().internal_res = 1U;
            ActiveGpu().pending_internal_res = 1U;
            return;
        }
        const SDL_Rect full{0, 0, kVramWidth, kVramHeight};
        BlitTexture(ActiveGpu().vram_1x.Get(), full, ActiveGpu().display_nx.Get(),
                    ScaleRect(full, next), false);
    }
    ActiveGpu().internal_res = next;
    core::Log::Info("psyz", "internal resolution set to {}x ({}x{})", next, kVramWidth * next,
                    kVramHeight * next);
}

void FillTargetRect(SDL_GPUTexture* target, unsigned target_w, unsigned target_h,
                    const SDL_Rect& area, std::uint8_t r, std::uint8_t g, std::uint8_t b)
{
    SDL_GPUCommandBuffer* cmd = AcquireCmd();
    if (cmd == nullptr || area.w <= 0 || area.h <= 0)
    {
        return;
    }
    const std::array<ClearVertex, 4> quad = {{
        {static_cast<std::int16_t>(area.x), static_cast<std::int16_t>(area.y), r, g, b, 0},
        {static_cast<std::int16_t>(area.x + area.w), static_cast<std::int16_t>(area.y), r, g, b, 0},
        {static_cast<std::int16_t>(area.x), static_cast<std::int16_t>(area.y + area.h), r, g, b, 0},
        {static_cast<std::int16_t>(area.x + area.w), static_cast<std::int16_t>(area.y + area.h), r,
         g, b, 0},
    }};
    SDL_GPUDevice* dev = ActiveGpu().device.get();
    void* mapped = SDL_MapGPUTransferBuffer(dev, ActiveGpu().vtx_transfer.Get(), true);
    if (mapped == nullptr)
    {
        return;
    }
    std::memcpy(mapped, quad.data(), sizeof(quad));
    SDL_UnmapGPUTransferBuffer(dev, ActiveGpu().vtx_transfer.Get());

    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    const SDL_GPUTransferBufferLocation src{ActiveGpu().vtx_transfer.Get(), 0};
    const SDL_GPUBufferRegion dst{ActiveGpu().clear_vbuf.Get(), 0,
                                  static_cast<Uint32>(sizeof(quad))};
    SDL_UploadToGPUBuffer(copy, &src, &dst, true);
    SDL_EndGPUCopyPass(copy);

    SDL_GPUColorTargetInfo color_target{};
    color_target.texture = target;
    color_target.load_op = SDL_GPU_LOADOP_LOAD;
    color_target.store_op = SDL_GPU_STOREOP_STORE;
    SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &color_target, 1, nullptr);
    SDL_BindGPUGraphicsPipeline(pass, ActiveGpu().clear_pipe.Get());
    const ClearUbo ubo{static_cast<float>(target_w), static_cast<float>(target_h), 0.0F, 0.0F};
    SDL_PushGPUVertexUniformData(cmd, 0, &ubo, sizeof(ubo));
    const SDL_GPUBufferBinding vb{ActiveGpu().clear_vbuf.Get(), 0};
    SDL_BindGPUVertexBuffers(pass, 0, &vb, 1);
    SDL_DrawGPUPrimitives(pass, kClearQuadVertices, 1, 0, 0);
    SDL_EndGPURenderPass(pass);
}

void CopyTextureBounced(SDL_GPUCopyPass* copy, SDL_GPUTexture* target, SDL_GPUTexture* staging,
                        const SDL_Rect& src_r, int dst_x, int dst_y)
{
    const SDL_GPUTextureLocation src{
        target, 0, 0, static_cast<Uint32>(src_r.x), static_cast<Uint32>(src_r.y), 0};
    const SDL_GPUTextureLocation bounce{
        staging, 0, 0, static_cast<Uint32>(src_r.x), static_cast<Uint32>(src_r.y), 0};
    const SDL_GPUTextureLocation dst{
        target, 0, 0, static_cast<Uint32>(dst_x), static_cast<Uint32>(dst_y), 0};
    SDL_CopyGPUTextureToTexture(copy, &src, &bounce, static_cast<Uint32>(src_r.w),
                                static_cast<Uint32>(src_r.h), 1, false);
    SDL_CopyGPUTextureToTexture(copy, &bounce, &dst, static_cast<Uint32>(src_r.w),
                                static_cast<Uint32>(src_r.h), 1, false);
}

void CopyMoveImageTarget(SDL_GPUCopyPass* copy, SDL_GPUTexture* target, SDL_GPUTexture* staging,
                         const SDL_Rect& src_r, int dst_x, int dst_y, bool overlaps, int scale)
{
    if (!overlaps)
    {
        CopyTextureBounced(copy, target, staging,
                           {src_r.x * scale, src_r.y * scale, src_r.w * scale, src_r.h * scale},
                           dst_x * scale, dst_y * scale);
        return;
    }
    for (int row = 0; row < src_r.h; ++row)
    {
        CopyTextureBounced(copy, target, staging,
                           {src_r.x * scale, (src_r.y + row) * scale, src_r.w * scale, scale},
                           dst_x * scale, (dst_y + row) * scale);
    }
}

bool UploadTransferToTexture(SDL_GPUTexture* dst_tex, Uint32 offset, Uint32 pixels_per_row,
                             const SDL_Rect& dst_rect)
{
    SDL_GPUCommandBuffer* cmd = AcquireCmd();
    if (cmd == nullptr)
    {
        return false;
    }
    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    const SDL_GPUTextureTransferInfo src{ActiveGpu().upload_transfer.Get(), offset, pixels_per_row,
                                         static_cast<Uint32>(dst_rect.h)};
    const SDL_GPUTextureRegion dst{dst_tex,
                                   0,
                                   0,
                                   static_cast<Uint32>(dst_rect.x),
                                   static_cast<Uint32>(dst_rect.y),
                                   0,
                                   static_cast<Uint32>(dst_rect.w),
                                   static_cast<Uint32>(dst_rect.h),
                                   1};
    SDL_UploadToGPUTexture(copy, &src, &dst, false);
    SDL_EndGPUCopyPass(copy);
    return true;
}

std::uint8_t* MapUploadTransfer(Uint32 bytes, Uint32& out_offset)
{
    if (bytes > kVramBytes)
    {
        return nullptr;
    }
    Uint32 aligned = (ActiveGpu().upload_used + kUploadAlign - 1U) & ~(kUploadAlign - 1U);
    bool cycle = ActiveGpu().upload_needs_cycle;
    if (cycle || aligned + bytes > kVramBytes)
    {
        aligned = 0;
        cycle = true;
    }
    auto* base = static_cast<std::uint8_t*>(SDL_MapGPUTransferBuffer(
        ActiveGpu().device.get(), ActiveGpu().upload_transfer.Get(), cycle));
    if (base == nullptr)
    {
        return nullptr;
    }
    ActiveGpu().upload_used = aligned + bytes;
    ActiveGpu().upload_needs_cycle = false;
    out_offset = aligned;
    return base + aligned;
}

void EnsurePresentTexture(unsigned w, unsigned h)
{
    if (w == 0U || h == 0U ||
        (ActiveGpu().present_tex && ActiveGpu().present_tex_w == w &&
         ActiveGpu().present_tex_h == h))
    {
        return;
    }
    if (ActiveGpu().present_tex)
    {
        SubmitCmdAndWait();
        SDL_WaitForGPUIdle(ActiveGpu().device.get());
        ActiveGpu().present_tex.Reset();
    }
    ActiveGpu().present_tex = CreateVramTexture(w, h, SDL_GPU_TEXTUREUSAGE_SAMPLER);
    ActiveGpu().present_tex_w = ActiveGpu().present_tex ? w : 0U;
    ActiveGpu().present_tex_h = ActiveGpu().present_tex ? h : 0U;
}

SDL_GPUTexture* PrepareRgb24()
{
    const auto w = static_cast<unsigned>(std::max(1, ActiveGpu().disp_w));
    const auto h = static_cast<unsigned>(std::max(1, ActiveGpu().disp_h));
    EnsureRgb24Texture(w, h);
    if (ActiveGpu().rgb24_tex && !ActiveGpu().rgb24_dirty)
    {
        return ActiveGpu().rgb24_tex.Get();
    }
    Uint32 offset = 0;
    if (!ActiveGpu().rgb24_tex || !StageRgb24Pixels(offset))
    {
        return nullptr;
    }
    const SDL_Rect dst{0, 0, ActiveGpu().disp_w, ActiveGpu().disp_h};
    if (!UploadTransferToTexture(ActiveGpu().rgb24_tex.Get(), offset,
                                 static_cast<Uint32>(ActiveGpu().disp_w), dst))
    {
        return nullptr;
    }
    ActiveGpu().rgb24_dirty = false;
    return ActiveGpu().rgb24_tex.Get();
}

bool DownloadTextureRegion(SDL_GPUTexture* tex, int x, int y, int w, int h, std::uint8_t* out)
{
    const auto bytes = static_cast<Uint32>(w) * static_cast<Uint32>(h) * kRgbaBytesPerPixel;
    Draw_ExequeSync();
    SDL_GPUCommandBuffer* cmd = AcquireCmd();
    if (cmd == nullptr)
    {
        return false;
    }
    SDL_GPUDevice* dev = ActiveGpu().device.get();
    GpuTransferBufferHandle temp_buf;
    SDL_GPUTransferBuffer* buf = ActiveGpu().download_transfer.Get();
    if (bytes > kVramBytes)
    {
        const SDL_GPUTransferBufferCreateInfo info{SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD, bytes, 0};
        temp_buf.Reset(dev, SDL_CreateGPUTransferBuffer(dev, &info));
        if (!temp_buf)
        {
            return false;
        }
        buf = temp_buf.Get();
    }
    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    const SDL_GPUTextureRegion region{tex,
                                      0,
                                      0,
                                      static_cast<Uint32>(x),
                                      static_cast<Uint32>(y),
                                      0,
                                      static_cast<Uint32>(w),
                                      static_cast<Uint32>(h),
                                      1};
    const SDL_GPUTextureTransferInfo transfer{buf, 0, 0, 0};
    SDL_DownloadFromGPUTexture(copy, &region, &transfer);
    SDL_EndGPUCopyPass(copy);
    SubmitCmdAndWait();

    const void* mapped = SDL_MapGPUTransferBuffer(dev, buf, false);
    if (mapped != nullptr)
    {
        std::memcpy(out, mapped, bytes);
        SDL_UnmapGPUTransferBuffer(dev, buf);
    }
    return mapped != nullptr;
}

void HandleRgb24ModeTransition(bool prev_rgb24)
{
    if (!prev_rgb24 && ActiveGpu().display_rgb24)
    {
        if (!ActiveGpu().rgb24_shadow_valid || ActiveGpu().rgb24_shadow.size() != kVramPixels)
        {
            ActiveGpu().rgb24_shadow.assign(kVramPixels, 0U);
            ActiveGpu().rgb24_shadow_valid = true;
        }
    }
    else if (prev_rgb24 && !ActiveGpu().display_rgb24)
    {
        if (ActiveGpu().internal_res > 1U && ActiveGpu().display_nx && ActiveGpu().vram_1x)
        {
            const SDL_Rect full{0, 0, kVramWidth, kVramHeight};
            BlitTexture(ActiveGpu().vram_1x.Get(), full, ActiveGpu().display_nx.Get(),
                        ScaleRect(full, ActiveGpu().internal_res), false);
        }
        if (ActiveGpu().wide_target)
        {
            SyncVramDisplayBuffersToWide();
        }
    }
}

void CopyTextureRegion(SDL_GPUCopyPass* copy, SDL_GPUTexture* src_tex, SDL_GPUTexture* dst_tex,
                       const SDL_Rect& area)
{
    if (area.w <= 0 || area.h <= 0)
    {
        return;
    }
    const SDL_GPUTextureLocation src{
        src_tex, 0, 0, static_cast<Uint32>(area.x), static_cast<Uint32>(area.y), 0};
    const SDL_GPUTextureLocation dst{
        dst_tex, 0, 0, static_cast<Uint32>(area.x), static_cast<Uint32>(area.y), 0};
    SDL_CopyGPUTextureToTexture(copy, &src, &dst, static_cast<Uint32>(area.w),
                                static_cast<Uint32>(area.h), 1, false);
}

}

using namespace gpu_detail;

namespace
{
struct GpuSnapshotPod
{
    std::int32_t disp_x = 0;
    std::int32_t disp_y = 0;
    std::int32_t disp_w = static_cast<std::int32_t>(kDefaultDisplayWidth);
    std::int32_t disp_h = static_cast<std::int32_t>(kDefaultDisplayHeight);
    std::int32_t disp_horiz = static_cast<std::int32_t>(kDefaultDisplayWidth);
    std::int32_t draw_offset_x = 0;
    std::int32_t draw_offset_y = 0;
    std::int32_t area_start_x = 0;
    std::int32_t area_start_y = 0;
    std::int32_t area_end_x = kVramWidth - 1;
    std::int32_t area_end_y = kVramHeight - 1;
    std::uint32_t cur_twin = kDefaultTwin;
    std::uint16_t cur_tpage = 0;
    std::uint8_t flags = 0;
    std::uint8_t pad = 0;
};

constexpr std::uint8_t kGpuFlagDispOn = 0x01U;
constexpr std::uint8_t kGpuFlagRgb24 = 0x02U;
constexpr std::uint8_t kGpuFlagFlipX = 0x04U;
constexpr std::uint8_t kGpuFlagFlipY = 0x08U;
constexpr std::uint8_t kGpuFlagDither = 0x10U;
constexpr std::uint8_t kGpuFlagSetMask = 0x20U;
constexpr std::uint8_t kGpuFlagCheckMask = 0x40U;

GpuSnapshotPod PackGpuSnapshotPod()
{
    GpuSnapshotPod pod{};
    pod.disp_x = ActiveGpu().disp_x;
    pod.disp_y = ActiveGpu().disp_y;
    pod.disp_w = ActiveGpu().disp_w;
    pod.disp_h = ActiveGpu().disp_h;
    pod.disp_horiz = ActiveGpu().disp_horiz;
    pod.draw_offset_x = ActiveGpu().draw_offset_x;
    pod.draw_offset_y = ActiveGpu().draw_offset_y;
    pod.area_start_x = ActiveGpu().area_start_x;
    pod.area_start_y = ActiveGpu().area_start_y;
    pod.area_end_x = ActiveGpu().area_end_x;
    pod.area_end_y = ActiveGpu().area_end_y;
    pod.cur_twin = ActiveGpu().cur_twin;
    pod.cur_tpage = ActiveGpu().cur_tpage;
    pod.flags = static_cast<std::uint8_t>((ActiveGpu().disp_on ? kGpuFlagDispOn : 0U) |
                                          (ActiveGpu().display_rgb24 ? kGpuFlagRgb24 : 0U) |
                                          (ActiveGpu().tex_flip_x ? kGpuFlagFlipX : 0U) |
                                          (ActiveGpu().tex_flip_y ? kGpuFlagFlipY : 0U) |
                                          (ActiveGpu().dither_flag ? kGpuFlagDither : 0U) |
                                          (ActiveGpu().set_mask ? kGpuFlagSetMask : 0U) |
                                          (ActiveGpu().check_mask ? kGpuFlagCheckMask : 0U));
    return pod;
}

void ApplyGpuSnapshotPod(const GpuSnapshotPod& pod)
{
    ActiveGpu().disp_x = pod.disp_x;
    ActiveGpu().disp_y = pod.disp_y;
    ActiveGpu().disp_w = pod.disp_w;
    ActiveGpu().disp_h = pod.disp_h;
    ActiveGpu().disp_horiz = pod.disp_horiz;
    ActiveGpu().draw_offset_x = pod.draw_offset_x;
    ActiveGpu().draw_offset_y = pod.draw_offset_y;
    ActiveGpu().area_start_x = pod.area_start_x;
    ActiveGpu().area_start_y = pod.area_start_y;
    ActiveGpu().area_end_x = pod.area_end_x;
    ActiveGpu().area_end_y = pod.area_end_y;
    ActiveGpu().cur_twin = pod.cur_twin;
    ActiveGpu().cur_tpage = pod.cur_tpage;
    ActiveGpu().disp_on = (pod.flags & kGpuFlagDispOn) != 0U;
    ActiveGpu().display_rgb24 = (pod.flags & kGpuFlagRgb24) != 0U;
    ActiveGpu().tex_flip_x = (pod.flags & kGpuFlagFlipX) != 0U;
    ActiveGpu().tex_flip_y = (pod.flags & kGpuFlagFlipY) != 0U;
    ActiveGpu().dither_flag = (pod.flags & kGpuFlagDither) != 0U;
    ActiveGpu().set_mask = (pod.flags & kGpuFlagSetMask) != 0U;
    ActiveGpu().check_mask = (pod.flags & kGpuFlagCheckMask) != 0U;
    ActiveGpu().rgb24_dirty = true;
    const int sw = ActiveGpu().area_end_x - ActiveGpu().area_start_x + 1;
    const int sh = ActiveGpu().area_end_y - ActiveGpu().area_start_y + 1;
    ActiveGpu().scissor =
        (sw <= 0 || sh <= 0)
            ? SDL_Rect{0, 0, 0, 0}
            : ClampToVram({ActiveGpu().area_start_x, ActiveGpu().area_start_y, sw, sh});
}

}

bool ReadCanonicalVram16(std::span<std::uint8_t> vram_out)
{
    if (!ActiveGpu().init_ok || !ActiveGpu().vram_1x || vram_out.size() != kVramRgb5551Bytes)
    {
        return false;
    }
    Draw_FlushBuffer();
    ActiveGpu().vram_rgba_scratch.resize(kVramBytes);
    if (!DownloadTextureRegion(ActiveGpu().vram_1x.Get(), 0, 0, kVramWidth, kVramHeight,
                               ActiveGpu().vram_rgba_scratch.data()))
    {
        return false;
    }
    ConvertRgbaToRgb5551(ActiveGpu().vram_rgba_scratch.data(),
                         reinterpret_cast<std::uint16_t*>(vram_out.data()), kVramPixels);
    return true;
}

bool CaptureVramAndGpuSnapshot(std::vector<std::uint8_t>& vram_out,
                               std::vector<std::uint8_t>& gpu_out)
{
    vram_out.resize(kVramRgb5551Bytes);
    if (!ReadCanonicalVram16(vram_out))
    {
        vram_out.clear();
        return false;
    }
    const GpuSnapshotPod pod = PackGpuSnapshotPod();
    gpu_out.clear();
    gpu_out.resize(sizeof(pod));
    std::memcpy(gpu_out.data(), &pod, sizeof(pod));
    return true;
}

bool RestoreVramAndGpuSnapshot(std::span<const std::uint8_t> vram_in,
                               std::span<const std::uint8_t> gpu_in)
{
    if (!ActiveGpu().init_ok || !ActiveGpu().vram_1x || vram_in.size() != kVramRgb5551Bytes ||
        gpu_in.size() != sizeof(GpuSnapshotPod))
    {
        return false;
    }
    Draw_FlushBuffer();
    ActiveGpu().rgb24_shadow.resize(kVramPixels);
    std::memcpy(ActiveGpu().rgb24_shadow.data(), vram_in.data(), kVramRgb5551Bytes);
    ActiveGpu().rgb24_shadow_valid = true;
    Uint32 offset = 0;
    auto* mapped = MapUploadTransfer(kVramBytes, offset);
    if (mapped == nullptr)
    {
        return false;
    }
    ConvertRgb5551ToRgba(reinterpret_cast<const std::uint16_t*>(vram_in.data()), mapped,
                         kVramPixels);
    SDL_UnmapGPUTransferBuffer(ActiveGpu().device.get(), ActiveGpu().upload_transfer.Get());

    const SDL_Rect full{0, 0, kVramWidth, kVramHeight};
    if (!UploadTransferToTexture(ActiveGpu().vram_1x.Get(), offset, static_cast<Uint32>(kVramWidth),
                                 full))
    {
        return false;
    }
    MarkVramDirty(full);
    if (ActiveGpu().internal_res > 1U && ActiveGpu().display_nx)
    {
        BlitTexture(ActiveGpu().vram_1x.Get(), full, ActiveGpu().display_nx.Get(),
                    ScaleRect(full, ActiveGpu().internal_res), false);
    }
    if (ActiveGpu().wide_target)
    {
        SyncVramDisplayBuffersToWide();
    }
    GpuSnapshotPod pod{};
    std::memcpy(&pod, gpu_in.data(), sizeof(pod));
    ApplyGpuSnapshotPod(pod);
    return true;
}

}

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    using namespace psx::gpu_detail;

    void Draw_ClearImage(RECT* rect, std::uint8_t r, std::uint8_t g, std::uint8_t b)
    {
        if (rect == nullptr || rect->w <= 0 || rect->h <= 0)
        {
            return;
        }
        if (!ActiveGpu().device && !InitPlatform())
        {
            return;
        }
        Draw_FlushBuffer();
        const std::uint8_t r5 = To15BitChannel(r);
        const std::uint8_t g5 = To15BitChannel(g);
        const std::uint8_t b5 = To15BitChannel(b);
        const SDL_Rect area = ClampToVram({rect->x, rect->y, rect->w, rect->h});
        if (area.w <= 0 || area.h <= 0)
        {
            return;
        }
        FillTargetRect(ActiveGpu().vram_1x.Get(), kVramWidth, kVramHeight, area, r5, g5, b5);
        if (ActiveGpu().rgb24_shadow_valid)
        {
            constexpr unsigned kShiftG = 5U;
            constexpr unsigned kShiftB = 10U;
            const auto word = static_cast<std::uint16_t>(
                (static_cast<unsigned>(r) >> kColor8To5Shift) |
                ((static_cast<unsigned>(g) >> kColor8To5Shift) << kShiftG) |
                ((static_cast<unsigned>(b) >> kColor8To5Shift) << kShiftB));
            UpdateRgb24ShadowFill(area, word);
        }
        MarkVramDirty(area);
        if (ActiveGpu().internal_res > 1U && ActiveGpu().display_nx && !ActiveGpu().display_rgb24)
        {
            FillTargetRect(ActiveGpu().display_nx.Get(), kVramWidth * ActiveGpu().internal_res,
                           kVramHeight * ActiveGpu().internal_res,
                           ScaleRect(area, ActiveGpu().internal_res), r5, g5, b5);
        }
        if (ActiveGpu().widescreen_extra_cols > 0 && !ActiveGpu().display_rgb24 &&
            IsMainDisplayScissor(area) && EnsureWideTarget())
        {
            const SDL_Rect wide_area = WideScissorRect(area, ActiveGpu().widescreen_extra_cols);
            FillTargetRect(ActiveGpu().wide_target.Get(), ActiveGpu().wide_target_w,
                           ActiveGpu().wide_target_h,
                           ScaleRect(wide_area, ActiveGpu().internal_res), r5, g5, b5);
        }
    }

    const std::uint16_t* ResolveLoadImageSource(const GpuPacketWord* p)
    {
        const auto raw_addr = reinterpret_cast<std::uintptr_t>(p);
        if (raw_addr <= std::numeric_limits<std::uint32_t>::max())
        {
            const auto guest = static_cast<std::uint32_t>(raw_addr);
            if (psx::InRam(guest) || psx::InScratchpad(guest))
            {
                return reinterpret_cast<const std::uint16_t*>(psx::HostPointer(guest));
            }
        }
        return reinterpret_cast<const std::uint16_t*>(p);
    }

    bool UploadLoadImageRegion(const RECT& rect, const SDL_Rect& area,
                               const std::uint16_t* src_words, std::size_t pixels)
    {
        const auto bytes = static_cast<Uint32>(pixels * kRgbaBytesPerPixel);
        Uint32 base_offset = 0;
        auto* mapped = MapUploadTransfer(bytes, base_offset);
        if (mapped == nullptr)
        {
            return false;
        }
        ConvertRgb5551ToRgba(src_words, mapped, pixels);
        SDL_UnmapGPUTransferBuffer(ActiveGpu().device.get(), ActiveGpu().upload_transfer.Get());

        const auto offset =
            base_offset + static_cast<Uint32>((((area.y - rect.y) * rect.w) + (area.x - rect.x)) *
                                              kRgbaBytesPerPixel);
        if (!UploadTransferToTexture(ActiveGpu().vram_1x.Get(), offset, static_cast<Uint32>(rect.w),
                                     area))
        {
            return false;
        }
        if (ActiveGpu().rgb24_shadow_valid)
        {
            UpdateRgb24ShadowLoad(rect, area, src_words);
        }
        MarkVramDirty(area);
        if (ActiveGpu().internal_res > 1U && ActiveGpu().display_nx && !ActiveGpu().display_rgb24)
        {
            BlitTexture(ActiveGpu().vram_1x.Get(), area, ActiveGpu().display_nx.Get(),
                        ScaleRect(area, ActiveGpu().internal_res), false);
        }
        if (ActiveGpu().widescreen_extra_cols > 0 && !ActiveGpu().display_rgb24 &&
            IsMainDisplayScissor(area) && EnsureWideTarget())
        {
            const SDL_Rect wide_dst{area.x + ActiveGpu().widescreen_extra_cols, area.y, area.w,
                                    area.h};
            BlitTexture(ActiveGpu().vram_1x.Get(), area, ActiveGpu().wide_target.Get(),
                        ScaleRect(wide_dst, ActiveGpu().internal_res), false);
        }
        return true;
    }

    void Draw_LoadImage(RECT* rect, const GpuPacketWord* p)
    {
        if (rect == nullptr || p == nullptr || rect->w <= 0 || rect->h <= 0 ||
            rect->w * rect->h > kVramWidth * kVramHeight)
        {
            return;
        }
        if (!ActiveGpu().device && !InitPlatform())
        {
            return;
        }
        Draw_FlushBuffer();
        const SDL_Rect area = ClampToVram({rect->x, rect->y, rect->w, rect->h});
        if (area.w <= 0 || area.h <= 0)
        {
            return;
        }
        ++ActiveGpu().upload_total;
        const std::uint16_t* src_words = ResolveLoadImageSource(p);
        const std::size_t pixels =
            static_cast<std::size_t>(rect->w) * static_cast<std::size_t>(rect->h);
        const bool can_cache = !ActiveGpu().display_rgb24 && area.x == rect->x &&
                               area.y == rect->y && area.w == rect->w && area.h == rect->h;
        std::uint64_t content_hash = 0U;
        if (can_cache)
        {
            content_hash = core::Fnv1a64(
                {reinterpret_cast<const std::uint8_t*>(src_words), pixels * sizeof(std::uint16_t)});
            if (LookupUploadCache(area, content_hash))
            {
                ++ActiveGpu().upload_skips;
                return;
            }
        }
        if (UploadLoadImageRegion(*rect, area, src_words, pixels) && can_cache)
        {
            RecordUploadCache(area, content_hash);
        }
    }

    void Draw_StoreImage(RECT* rect, GpuPacketWord* p)
    {
        if (rect == nullptr || p == nullptr || rect->w <= 0 || rect->h <= 0 || rect->x < 0 ||
            rect->y < 0 || rect->x + rect->w > kVramWidth || rect->y + rect->h > kVramHeight ||
            !ActiveGpu().device || !ActiveGpu().vram_1x)
        {
            return;
        }
        const Uint32 bytes =
            static_cast<Uint32>(rect->w) * static_cast<Uint32>(rect->h) * kRgbaBytesPerPixel;
        if (ActiveGpu().readback_count == kMaxPendingStores ||
            ActiveGpu().readback_used + bytes > kVramBytes)
        {
            Draw_ExequeSync();
        }
        Draw_FlushBuffer();
        SDL_GPUCommandBuffer* cmd = AcquireCmd();
        if (cmd == nullptr)
        {
            return;
        }
        SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
        const SDL_GPUTextureRegion region{ActiveGpu().vram_1x.Get(),
                                          0,
                                          0,
                                          static_cast<Uint32>(rect->x),
                                          static_cast<Uint32>(rect->y),
                                          0,
                                          static_cast<Uint32>(rect->w),
                                          static_cast<Uint32>(rect->h),
                                          1};
        const SDL_GPUTextureTransferInfo transfer{
            ActiveGpu().download_transfer.Get(), ActiveGpu().readback_used,
            static_cast<Uint32>(rect->w), static_cast<Uint32>(rect->h)};
        SDL_DownloadFromGPUTexture(copy, &region, &transfer);
        SDL_EndGPUCopyPass(copy);
        SDL_GPUDevice* dev = ActiveGpu().device.get();
        ActiveGpu().readback_fence.Reset(
            dev, SDL_SubmitGPUCommandBufferAndAcquireFence(ActiveGpu().cmd));
        ActiveGpu().cmd = nullptr;
        ActiveGpu().upload_used = 0;
        ActiveGpu().upload_needs_cycle = true;
        ActiveGpu().readbacks[ActiveGpu().readback_count++] = {ActiveGpu().readback_used, rect->w,
                                                               rect->h, p};
        ActiveGpu().readback_used =
            (ActiveGpu().readback_used + bytes + kReadbackAlign - 1U) & ~(kReadbackAlign - 1U);
    }

    int Draw_ExequeSync(void)
    {
        if (ActiveGpu().readback_count == 0)
        {
            return 0;
        }
        SDL_GPUDevice* dev = ActiveGpu().device.get();
        if (ActiveGpu().readback_fence)
        {
            SDL_GPUFence* raw = ActiveGpu().readback_fence.Get();
            SDL_WaitForGPUFences(dev, true, &raw, 1);
            ActiveGpu().readback_fence.Reset();
        }
        const auto* mapped = static_cast<const std::uint8_t*>(
            SDL_MapGPUTransferBuffer(dev, ActiveGpu().download_transfer.Get(), false));
        if (mapped != nullptr)
        {
            for (std::size_t i = 0; i < ActiveGpu().readback_count; ++i)
            {
                const ReadbackEntry& entry = ActiveGpu().readbacks[i];
                ConvertRgbaToRgb5551(
                    mapped + entry.offset, reinterpret_cast<std::uint16_t*>(entry.dst),
                    static_cast<std::size_t>(entry.w) * static_cast<std::size_t>(entry.h));
            }
            SDL_UnmapGPUTransferBuffer(dev, ActiveGpu().download_transfer.Get());
        }
        ActiveGpu().readback_count = 0;
        ActiveGpu().readback_used = 0;
        return 0;
    }

    void MirrorMoveImageWideCopy(SDL_GPUCopyPass* copy, const SDL_Rect& src_r, int dx, int dy,
                                 bool overlaps)
    {
        const SDL_Rect dst_r{dx, dy, src_r.w, src_r.h};
        if (ActiveGpu().widescreen_extra_cols <= 0 || ActiveGpu().display_rgb24 ||
            !ActiveGpu().wide_target || !IsMainDisplayScissor(src_r) ||
            !IsMainDisplayScissor(dst_r) || !EnsureWideDst())
        {
            return;
        }
        const int extra = ActiveGpu().widescreen_extra_cols;
        const bool full_w = src_r.x == 0 && dx == 0 && src_r.w == kWideBaseWidth;
        const SDL_Rect wide_src_r = full_w ? SDL_Rect{0, src_r.y, WideLogicalWidth(), src_r.h}
                                           : SDL_Rect{src_r.x + extra, src_r.y, src_r.w, src_r.h};
        const int wide_dx = full_w ? 0 : (dx + extra);
        CopyMoveImageTarget(copy, ActiveGpu().wide_target.Get(), ActiveGpu().wide_dst.Get(),
                            wide_src_r, wide_dx, dy, overlaps,
                            static_cast<int>(ActiveGpu().internal_res));
    }

    void MirrorMoveImageWideFromOffscreen(const SDL_Rect& src_r, const SDL_Rect& dst_r)
    {
        if (ActiveGpu().widescreen_extra_cols <= 0 || ActiveGpu().display_rgb24 ||
            !ActiveGpu().wide_target || IsMainDisplayScissor(src_r) || !IsMainDisplayScissor(dst_r))
        {
            return;
        }
        const SDL_Rect wide_dst_r{dst_r.x + ActiveGpu().widescreen_extra_cols, dst_r.y, dst_r.w,
                                  dst_r.h};
        BlitTexture(ActiveGpu().vram_1x.Get(), dst_r, ActiveGpu().wide_target.Get(),
                    ScaleRect(wide_dst_r, ActiveGpu().internal_res), false);
    }

    void Draw_MoveImage(RECT* rect, unsigned int x, unsigned int y)
    {
        if (rect == nullptr || (std::cmp_equal(rect->x, x) && std::cmp_equal(rect->y, y)))
        {
            return;
        }
        Draw_FlushBuffer();
        const int sx = std::clamp(static_cast<int>(rect->x), 0, kVramWidth - 1);
        const int sy = std::clamp(static_cast<int>(rect->y), 0, kVramHeight - 1);
        const int dx = std::clamp(static_cast<int>(x), 0, kVramWidth - 1);
        const int dy = std::clamp(static_cast<int>(y), 0, kVramHeight - 1);
        const int cw =
            std::clamp(static_cast<int>(rect->w), 0, std::min(kVramWidth - sx, kVramWidth - dx));
        const int ch =
            std::clamp(static_cast<int>(rect->h), 0, std::min(kVramHeight - sy, kVramHeight - dy));
        if (cw <= 0 || ch <= 0)
        {
            return;
        }
        SDL_GPUCommandBuffer* cmd = AcquireCmd();
        if (cmd == nullptr)
        {
            return;
        }
        SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
        const SDL_Rect src_r{sx, sy, cw, ch};
        const SDL_Rect dst_r{dx, dy, cw, ch};
        const bool overlaps = RectsIntersect(src_r, dst_r);
        CopyMoveImageTarget(copy, ActiveGpu().vram_1x.Get(), ActiveGpu().vram_sample.Get(), src_r,
                            dx, dy, overlaps, 1);
        if (ActiveGpu().internal_res > 1U && ActiveGpu().display_nx && EnsureDstNx())
        {
            CopyMoveImageTarget(copy, ActiveGpu().display_nx.Get(), ActiveGpu().dst_nx.Get(), src_r,
                                dx, dy, overlaps, static_cast<int>(ActiveGpu().internal_res));
        }
        MirrorMoveImageWideCopy(copy, src_r, dx, dy, overlaps);
        SDL_EndGPUCopyPass(copy);
        MirrorMoveImageWideFromOffscreen(src_r, dst_r);
        UpdateRgb24ShadowMove(src_r, dx, dy);
        MarkVramDirty(dst_r);
    }
}
// NOLINTEND(readability-identifier-naming)
