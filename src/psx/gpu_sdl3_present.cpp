#include "psx/backend.h"
#include "psx/host_platform.h"
#include "psx/psyq/libgpu.h"

#include "core/log.h"
#include "core/profile.h"
#include "gpu_sdl3_internal.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <utility>
#include <vector>

namespace psx
{
namespace gpu_detail
{
namespace
{
SDL_Rect FitToWindow(float aspect, int win_w, int win_h)
{
    if (aspect <= 0.0F || win_w <= 0 || win_h <= 0)
    {
        return {0, 0, win_w, win_h};
    }
    const float win_aspect = static_cast<float>(win_w) / static_cast<float>(win_h);
    constexpr float kRoundHalf = 0.5F;
    SDL_Rect r{};
    if (win_aspect > aspect)
    {
        r.h = win_h;
        r.w = static_cast<int>((static_cast<float>(win_h) * aspect) + kRoundHalf);
    }
    else
    {
        r.w = win_w;
        r.h = static_cast<int>((static_cast<float>(win_w) / aspect) + kRoundHalf);
    }
    r.x = (win_w - r.w) / 2;
    r.y = (win_h - r.h) / 2;
    return r;
}

} // namespace

unsigned char* AllocRgb24Region(int x, int y, int w, int h)
{
    if (w <= 0 || h <= 0 || w > kVramWidth || h > kVramHeight)
    {
        return nullptr;
    }
    const auto width_u = static_cast<std::size_t>(w);
    const auto height_u = static_cast<std::size_t>(h);
    auto* pixels =
        static_cast<unsigned char*>(std::calloc(width_u * height_u, kRgb24BytesPerPixel));
    if (pixels == nullptr || x < 0 || x >= kVramWidth || y >= kVramHeight || y <= -h)
    {
        return pixels;
    }
    const int words = std::min(((w * kRgb24BytesPerPixel) + 1) / 2, kVramWidth - x);
    const auto words_u = static_cast<std::size_t>(words);
    const int first = y < 0 ? -y : 0;
    const int last = std::min(h, kVramHeight - y);
    const auto count = words_u * static_cast<std::size_t>(last - first);
    std::vector<std::uint16_t> raw((count + 1U) & ~std::size_t{1U}, 0);
    RECT rect{static_cast<std::int16_t>(x), static_cast<std::int16_t>(y + first),
              static_cast<std::int16_t>(words), static_cast<std::int16_t>(last - first)};
    StoreImage(&rect, reinterpret_cast<std::uint32_t*>(raw.data()));
    DrawSync(0);
    const std::size_t row_bytes = std::min(words_u * 2U, width_u * kRgb24BytesPerPixel);
    for (int row = first; row < last; ++row)
    {
        const auto row_u = static_cast<std::size_t>(row);
        const auto src_row = static_cast<std::size_t>(row - first);
        for (std::size_t b = 0; b < row_bytes; ++b)
        {
            const std::uint16_t word = raw[(src_row * words_u) + (b / 2U)];
            pixels[(row_u * width_u * kRgb24BytesPerPixel) + b] =
                static_cast<unsigned char>(word >> ((b & 1U) * kByteShift));
        }
    }
    return pixels;
}

namespace
{

SDL_GPUTexture* StagePresentCrop(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* src_tex,
                                 const SDL_Rect& src_rect, unsigned scale, SDL_Rect& out_rect)
{
    const int tex_w = kVramWidth * static_cast<int>(scale);
    const int tex_h = kVramHeight * static_cast<int>(scale);
    if (ActiveGpu().present_tex == nullptr || src_rect.x < 0 || src_rect.y < 0 ||
        src_rect.x + src_rect.w > tex_w || src_rect.y + src_rect.h > tex_h ||
        std::cmp_not_equal(src_rect.w, ActiveGpu().present_tex_w) ||
        std::cmp_not_equal(src_rect.h, ActiveGpu().present_tex_h))
    {
        out_rect = src_rect;
        return src_tex;
    }
    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    const SDL_GPUTextureLocation src{
        src_tex, 0, 0, static_cast<Uint32>(src_rect.x), static_cast<Uint32>(src_rect.y), 0};
    const SDL_GPUTextureLocation dst{ActiveGpu().present_tex, 0, 0, 0, 0, 0};
    SDL_CopyGPUTextureToTexture(copy, &src, &dst, static_cast<Uint32>(src_rect.w),
                                static_cast<Uint32>(src_rect.h), 1, false);
    SDL_EndGPUCopyPass(copy);
    out_rect = {0, 0, src_rect.w, src_rect.h};
    return ActiveGpu().present_tex;
}

void BlitDisplayToSwapchain(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* swapchain, Uint32 sc_w,
                            Uint32 sc_h, SDL_GPUTexture* rgb24)
{
    const unsigned n = (rgb24 != nullptr) ? 1U : ActiveGpu().internal_res;
    SDL_GPUTexture* default_tex = (n > 1U) ? ActiveGpu().display_nx : ActiveGpu().vram_1x;
    SDL_GPUTexture* src_tex = (rgb24 != nullptr) ? rgb24 : default_tex;
    const int scale = static_cast<int>(n);
    SDL_Rect src_rect{
        rgb24 != nullptr ? 0 : ActiveGpu().disp_x * scale,
        rgb24 != nullptr ? 0 : ActiveGpu().disp_y * scale,
        ActiveGpu().disp_w * scale,
        ActiveGpu().disp_h * scale,
    };
    float aspect =
        ActiveGpu().aspect_mode == PSYZ_ASPECT_DISPLAY
            ? (kAspectFourThirds * (static_cast<float>(ActiveGpu().disp_horiz) / kBaseHorizRange))
            : (static_cast<float>(ActiveGpu().disp_w) /
               static_cast<float>(std::max(1, ActiveGpu().disp_h)));
    if (ActiveGpu().debug_show_vram)
    {
        src_rect = {0, 0, kVramWidth * scale, kVramHeight * scale};
        aspect = static_cast<float>(kVramWidth) / static_cast<float>(kVramHeight);
    }
    else if (rgb24 == nullptr && ActiveGpu().present_linear)
    {
        src_tex = StagePresentCrop(cmd, src_tex, src_rect, n, src_rect);
    }
    const SDL_Rect dst_rect =
        (ActiveGpu().aspect_fill && !ActiveGpu().debug_show_vram)
            ? SDL_Rect{0, 0, static_cast<int>(sc_w), static_cast<int>(sc_h)}
            : FitToWindow(aspect, static_cast<int>(sc_w), static_cast<int>(sc_h));
    ActiveGpu().last_dst_rect = dst_rect;
    BlitTexture(src_tex, src_rect, swapchain, dst_rect, true, ActiveGpu().present_linear);
}

void RenderSwapchainOverlay(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* swapchain)
{
    if (ActiveGpu().overlay_prepare_cb != nullptr)
    {
        ActiveGpu().overlay_prepare_cb(cmd);
    }
    if (ActiveGpu().overlay_render_cb != nullptr)
    {
        SDL_GPUColorTargetInfo target{};
        target.texture = swapchain;
        target.load_op = SDL_GPU_LOADOP_LOAD;
        target.store_op = SDL_GPU_STOREOP_STORE;
        SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &target, 1, nullptr);
        ActiveGpu().overlay_render_cb(cmd, pass);
        SDL_EndGPURenderPass(pass);
    }
}

void PresentToSwapchain(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* swapchain, Uint32 sc_w,
                        Uint32 sc_h, SDL_GPUTexture* rgb24)
{
    if (!ActiveGpu().disp_on)
    {
        SDL_GPUColorTargetInfo blank{};
        blank.texture = swapchain;
        blank.clear_color = {0.0F, 0.0F, 0.0F, 1.0F};
        blank.load_op = SDL_GPU_LOADOP_CLEAR;
        blank.store_op = SDL_GPU_STOREOP_STORE;
        SDL_EndGPURenderPass(SDL_BeginGPURenderPass(cmd, &blank, 1, nullptr));
    }
    else
    {
        BlitDisplayToSwapchain(cmd, swapchain, sc_w, sc_h, rgb24);
    }
    RenderSwapchainOverlay(cmd, swapchain);
}

SDL_GPUTexture* PrepareFrameTargets()
{
    Draw_FlushBuffer();
    ApplyPendingInternalRes();
    ApplyPendingDisplaySettings();
    if (ActiveGpu().overlay_frame_cb != nullptr)
    {
        ActiveGpu().overlay_frame_cb();
        ApplyPendingInternalRes();
        ApplyPendingDisplaySettings();
    }
    SDL_GPUTexture* rgb24 =
        (ActiveGpu().disp_on && ActiveGpu().display_rgb24 && !ActiveGpu().debug_show_vram)
            ? PrepareRgb24()
            : nullptr;
    if (ActiveGpu().present_linear && ActiveGpu().disp_on && !ActiveGpu().debug_show_vram &&
        rgb24 == nullptr && ActiveGpu().disp_w > 0 && ActiveGpu().disp_h > 0)
    {
        EnsurePresentTexture(static_cast<unsigned>(ActiveGpu().disp_w) * ActiveGpu().internal_res,
                             static_cast<unsigned>(ActiveGpu().disp_h) * ActiveGpu().internal_res);
    }
    return rgb24;
}

unsigned char* AllocRgb888Region(SDL_GPUTexture* tex, int x, int y, int w, int h,
                                 bool swap_rb = false)
{
    if (ActiveGpu().device == nullptr || tex == nullptr || w <= 0 || h <= 0)
    {
        return nullptr;
    }
    const std::size_t pixels = static_cast<std::size_t>(w) * static_cast<std::size_t>(h);
    auto* out = static_cast<unsigned char*>(std::malloc(pixels * kRgb24BytesPerPixel));
    std::vector<std::uint8_t> rgba(pixels * kRgbaBytesPerPixel);
    if (out == nullptr || !DownloadTextureRegion(tex, x, y, w, h, rgba.data()))
    {
        std::free(out);
        return nullptr;
    }
    const std::size_t r_idx = swap_rb ? 2U : 0U;
    const std::size_t b_idx = swap_rb ? 0U : 2U;
    for (std::size_t i = 0; i < pixels; ++i)
    {
        const std::size_t src_off = i * kRgbaBytesPerPixel;
        const std::size_t dst_off = i * kRgb24BytesPerPixel;
        out[dst_off] = rgba[src_off + r_idx];
        out[dst_off + 1U] = rgba[src_off + 1U];
        out[dst_off + 2U] = rgba[src_off + b_idx];
    }
    return out;
}

bool IsBgraFormat(SDL_GPUTextureFormat format) noexcept
{
    return format == SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM ||
           format == SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM_SRGB;
}

SDL_GPUTexture* EnsureCompositeTexture(unsigned w, unsigned h, SDL_GPUTextureFormat format)
{
    if (ActiveGpu().device == nullptr || w == 0U || h == 0U ||
        format == SDL_GPU_TEXTUREFORMAT_INVALID)
    {
        return nullptr;
    }
    if (ActiveGpu().composite_tex != nullptr && ActiveGpu().composite_tex_w == w &&
        ActiveGpu().composite_tex_h == h && ActiveGpu().composite_tex_format == format)
    {
        return ActiveGpu().composite_tex;
    }
    if (ActiveGpu().composite_tex != nullptr)
    {
        SDL_ReleaseGPUTexture(ActiveGpu().device, ActiveGpu().composite_tex);
        ActiveGpu().composite_tex = nullptr;
    }
    SDL_GPUTextureCreateInfo info{};
    info.type = SDL_GPU_TEXTURETYPE_2D;
    info.format = format;
    info.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
    info.width = w;
    info.height = h;
    info.layer_count_or_depth = 1;
    info.num_levels = 1;
    info.sample_count = SDL_GPU_SAMPLECOUNT_1;
    ActiveGpu().composite_tex = SDL_CreateGPUTexture(ActiveGpu().device, &info);
    ActiveGpu().composite_tex_w = ActiveGpu().composite_tex != nullptr ? w : 0U;
    ActiveGpu().composite_tex_h = ActiveGpu().composite_tex != nullptr ? h : 0U;
    ActiveGpu().composite_tex_format =
        ActiveGpu().composite_tex != nullptr ? format : SDL_GPU_TEXTUREFORMAT_INVALID;
    return ActiveGpu().composite_tex;
}

void UpdateFlashDamping()
{
    if (ActiveGpu().flash_reduction)
    {
        constexpr float kFlashDecayPerFrame = 0.08F;
        if (ActiveGpu().frame_flash_peak > 0.0F)
        {
            ActiveGpu().flash_damp_alpha =
                std::max(ActiveGpu().flash_damp_alpha, ActiveGpu().frame_flash_peak);
        }
        else
        {
            ActiveGpu().flash_damp_alpha =
                std::max(0.0F, ActiveGpu().flash_damp_alpha - kFlashDecayPerFrame);
        }
    }
    else
    {
        ActiveGpu().flash_damp_alpha = 0.0F;
    }
    ActiveGpu().frame_flash_peak = 0.0F;
}

void PresentSwapchainIfVisible(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* rgb24)
{
    if (!ActiveGpu().swapchain_ok || ActiveGpu().window == nullptr || !psx::IsHostWindowVisible())
    {
        return;
    }
    const SDL_WindowFlags wflags = SDL_GetWindowFlags(ActiveGpu().window);
    if ((wflags & (SDL_WINDOW_HIDDEN | SDL_WINDOW_MINIMIZED)) != 0U)
    {
        return;
    }
    SDL_GPUTexture* swapchain = nullptr;
    Uint32 sc_w = 0;
    Uint32 sc_h = 0;
    if (!SDL_AcquireGPUSwapchainTexture(cmd, ActiveGpu().window, &swapchain, &sc_w, &sc_h))
    {
        if (!ActiveGpu().swapchain_acquire_warned)
        {
            ActiveGpu().swapchain_acquire_warned = true;
            core::Log::Warn("psyz", "SDL_AcquireGPUSwapchainTexture failed: {}", SDL_GetError());
        }
        return;
    }
    if (swapchain != nullptr)
    {
        PresentToSwapchain(cmd, swapchain, sc_w, sc_h, rgb24);
    }
}

}

void PresentFrame()
{
    if (ActiveGpu().device == nullptr && !InitPlatform())
    {
        return;
    }
    if (psx::IsHostInBackground())
    {
        ActiveGpu().finish_time = SDL_GetPerformanceCounter();
        return;
    }
    SDL_GPUTexture* rgb24 = PrepareFrameTargets();
    SDL_GPUCommandBuffer* cmd = AcquireCmd();
    if (cmd == nullptr)
    {
        return;
    }
    PresentSwapchainIfVisible(cmd, rgb24);
    UpdateFlashDamping();
    ActiveGpu().last_batches = ActiveGpu().frame_batches;
    ActiveGpu().last_triangles = ActiveGpu().frame_triangles;
    ActiveGpu().last_hazard_flushes = ActiveGpu().frame_hazard_flushes;
    ActiveGpu().frame_batches = 0;
    ActiveGpu().frame_triangles = 0;
    ActiveGpu().frame_hazard_flushes = 0;
    ActiveGpu().finish_time = SDL_GetPerformanceCounter();
    SubmitFrame();
}

} // namespace gpu_detail

namespace
{
constexpr Uint64 kPausedFallbackNs = 16666667ULL;
}

using namespace gpu_detail;

void PresentDisplay()
{
    BOF3_ZONE_SCOPED_N("GPU::PresentDisplay");
    if (ConsumeHostTimingReset())
    {
        ActiveGpu().last_frame_time = SDL_GetPerformanceCounter();
        ActiveGpu().frame_deadline = ActiveGpu().last_frame_time;
        ActiveGpu().finish_time = ActiveGpu().last_frame_time;
        if (ActiveGpu().init_ok)
        {
            ConfigureVSync(ActiveGpu().target_fps);
        }
    }
    const std::uint64_t draw_start = SDL_GetPerformanceCounter();
    PresentFrame();
    if (ActiveGpu().perf_freq == 0)
    {
        return;
    }
    const std::uint64_t end = SDL_GetPerformanceCounter();
    const auto to_us = [](std::uint64_t a, std::uint64_t b)
    {
        return static_cast<double>(b - a) * kMicrosPerSecond /
               static_cast<double>(ActiveGpu().perf_freq);
    };
    ActiveGpu().stats.last_frame_time_us = to_us(ActiveGpu().last_frame_time, end);
    ActiveGpu().stats.last_draw_time_us = to_us(draw_start, ActiveGpu().finish_time);
    ActiveGpu().stats.target_frame_time_us = ActiveGpu().target_frame_us;
    ++ActiveGpu().stats.total_frames;
    ActiveGpu().stats.using_driver_vsync = ActiveGpu().use_driver_vsync;
    ActiveGpu().last_frame_time = end;
}

void PresentPausedFrame()
{
    PresentFrame();
    if (ActiveGpu().vsync_mode == PSYZ_VSYNC_LIMITLESS)
    {
        SDL_DelayPrecise(kPausedFallbackNs);
        return;
    }
    PaceOneVBlank();
}

bool ResolveCompositeTargetParams(int& cap_w, int& cap_h, SDL_GPUTextureFormat& fmt)
{
    cap_w = ActiveGpu().win_w;
    cap_h = ActiveGpu().win_h;
    if (ActiveGpu().window != nullptr)
    {
        int px_w = 0;
        int px_h = 0;
        SDL_GetWindowSizeInPixels(ActiveGpu().window, &px_w, &px_h);
        if (px_w > 0 && px_h > 0)
        {
            cap_w = px_w;
            cap_h = px_h;
        }
    }
    if (cap_w <= 0 || cap_h <= 0)
    {
        return false;
    }
    fmt = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    if (ActiveGpu().swapchain_ok && ActiveGpu().window != nullptr)
    {
        const SDL_GPUTextureFormat sc_fmt =
            SDL_GetGPUSwapchainTextureFormat(ActiveGpu().device, ActiveGpu().window);
        if (sc_fmt != SDL_GPU_TEXTUREFORMAT_INVALID)
        {
            fmt = sc_fmt;
        }
    }
    return true;
}

unsigned char* AllocCapturedCompositeFrame(int& width, int& height)
{
    if (ActiveGpu().device == nullptr || ActiveGpu().overlay_render_cb == nullptr)
    {
        return AllocCapturedFrame(width, height);
    }
    int cap_w = 0;
    int cap_h = 0;
    SDL_GPUTextureFormat fmt = SDL_GPU_TEXTUREFORMAT_INVALID;
    if (!ResolveCompositeTargetParams(cap_w, cap_h, fmt))
    {
        return AllocCapturedFrame(width, height);
    }
    SDL_GPUTexture* target =
        EnsureCompositeTexture(static_cast<unsigned>(cap_w), static_cast<unsigned>(cap_h), fmt);
    if (target == nullptr)
    {
        return AllocCapturedFrame(width, height);
    }
    SDL_GPUTexture* rgb24 = PrepareFrameTargets();
    SDL_GPUCommandBuffer* cmd = AcquireCmd();
    if (cmd == nullptr)
    {
        return nullptr;
    }
    PresentToSwapchain(cmd, target, static_cast<Uint32>(cap_w), static_cast<Uint32>(cap_h), rgb24);
    SubmitCmdAndWait();
    width = cap_w;
    height = cap_h;
    return AllocRgb888Region(target, 0, 0, cap_w, cap_h, IsBgraFormat(fmt));
}

} // namespace psx

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    using namespace psx::gpu_detail;

    unsigned char* Psyz_VideoAllocVramDump(int* w, int* h)
    {
        Draw_FlushBuffer();
        *w = kVramWidth;
        *h = kVramHeight;
        return AllocRgb888Region(ActiveGpu().vram_1x, 0, 0, kVramWidth, kVramHeight);
    }

    unsigned char* Psyz_VideoAllocCapturedFrame(int* w, int* h)
    {
        Draw_FlushBuffer();
        if (ActiveGpu().display_rgb24)
        {
            *w = ActiveGpu().disp_w;
            *h = ActiveGpu().disp_h;
            return AllocRgb24Region(ActiveGpu().disp_x, ActiveGpu().disp_y, *w, *h);
        }
        const unsigned n = ActiveGpu().internal_res;
        *w = ActiveGpu().disp_w * static_cast<int>(n);
        *h = ActiveGpu().disp_h * static_cast<int>(n);
        SDL_GPUTexture* src = n > 1U ? ActiveGpu().display_nx : ActiveGpu().vram_1x;
        return AllocRgb888Region(src, ActiveGpu().disp_x * static_cast<int>(n),
                                 ActiveGpu().disp_y * static_cast<int>(n), *w, *h);
    }
}
// NOLINTEND(readability-identifier-naming)
