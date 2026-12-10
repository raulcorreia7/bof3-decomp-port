#include "psx/backend.h"
#include "psx/video.h"

#include "core/log.h"
#include "core/profile.h"
#include "core/raii.h"
#include "frontend/host.h"
#include "frontend/shaders/psx_spv.h"
#include "frontend/video_sdl3.h"
#include "gpu_sdl3_internal.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <span>
#include <vector>

namespace frontend
{
namespace gpu_detail
{
namespace
{
PresentRect FitRectToWindow(float aspect, int win_w, int win_h) noexcept
{
    if (aspect <= 0.0F || win_w <= 0 || win_h <= 0)
    {
        return {0, 0, win_w, win_h};
    }
    const float win_aspect = static_cast<float>(win_w) / static_cast<float>(win_h);
    constexpr float kRoundHalf = 0.5F;
    PresentRect r{};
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

PresentRect IntegerRectInWindow(int win_w, int win_h, int disp_w, int disp_h,
                                float fallback_aspect) noexcept
{
    if (win_w <= 0 || win_h <= 0 || disp_w <= 0 || disp_h <= 0)
    {
        return FitRectToWindow(fallback_aspect, win_w, win_h);
    }
    const int scale = std::min(win_w / disp_w, win_h / disp_h);
    if (scale < 1)
    {
        return FitRectToWindow(fallback_aspect, win_w, win_h);
    }
    const int w = disp_w * scale;
    const int h = disp_h * scale;
    return {(win_w - w) / 2, (win_h - h) / 2, w, h};
}

PresentLayout Crop16x9Layout(int win_w, int win_h, PresentRect full_src,
                             float display_aspect) noexcept
{
    constexpr float kAspect16x9 = 16.0F / 9.0F;
    const PresentRect dst = FitRectToWindow(kAspect16x9, win_w, win_h);
    PresentRect src = full_src;
    if (display_aspect > 0.0F && display_aspect < kAspect16x9 && full_src.h > 0)
    {
        const float keep = display_aspect / kAspect16x9;
        const int crop_h = std::clamp(
            static_cast<int>(std::lround(static_cast<float>(full_src.h) * keep)), 1, full_src.h);
        src.y = full_src.y + ((full_src.h - crop_h) / 2);
        src.h = crop_h;
    }
    return {src, dst};
}

}

unsigned char* AllocRgb24Region(int x, int y, int w, int h)
{
    if (w <= 0 || h <= 0 || w > kVramWidth || h > kVramHeight)
    {
        return nullptr;
    }
    const auto width_u = static_cast<std::size_t>(w);
    const auto height_u = static_cast<std::size_t>(h);
    core::UniqueMalloc<unsigned char> pixels =
        core::MakeUniqueCalloc<unsigned char>(width_u * height_u * kRgb24BytesPerPixel);
    if (!pixels || x < 0 || x >= kVramWidth || y >= kVramHeight || y <= -h ||
        !ActiveGpu().rgb24_shadow_valid || ActiveGpu().rgb24_shadow.size() != kVramPixels)
    {
        return pixels.release();
    }
    const int words = std::min(((w * kRgb24BytesPerPixel) + 1) / 2, kVramWidth - x);
    const auto words_u = static_cast<std::size_t>(words);
    const int first = y < 0 ? -y : 0;
    const int last = std::min(h, kVramHeight - y);
    const std::size_t row_bytes = std::min(words_u * 2U, width_u * kRgb24BytesPerPixel);
    for (int row = first; row < last; ++row)
    {
        const auto row_u = static_cast<std::size_t>(row);
        const auto src_y = static_cast<std::size_t>(y) + static_cast<std::size_t>(row);
        const auto* src_words = ActiveGpu().rgb24_shadow.data() + (src_y * kVramWidth) + x;
        std::memcpy(pixels.get() + (row_u * width_u * kRgb24BytesPerPixel), src_words, row_bytes);
    }
    return pixels.release();
}

bool WidePresentActive() noexcept
{
    const GpuContext& gpu = ActiveGpu();
    return psx::WidescreenHostExtraCols() > 0 && !gpu.display_rgb24 && !gpu.debug_show_vram &&
           static_cast<bool>(gpu.wide_target) && gpu.disp_x == 0 && gpu.disp_w == kWideBaseWidth &&
           gpu.disp_y >= 0 && (gpu.disp_y + gpu.disp_h) <= kWideBaseHeight;
}

int EffectiveDisplayWidth() noexcept
{
    return WidePresentActive() ? WideLogicalWidth() : ActiveGpu().disp_w;
}

namespace
{

void DrawFullscreenPassBindings(SDL_GPUCommandBuffer* cmd, SDL_GPUGraphicsPipeline* pipe,
                                SDL_GPUTexture* target_tex, bool clear_target,
                                const SDL_Rect& viewport_rect,
                                std::span<const SDL_GPUTextureSamplerBinding> bindings,
                                const PresentUbo& ubo)
{
    SDL_GPUColorTargetInfo color_target{};
    color_target.texture = target_tex;
    color_target.clear_color = {0.0F, 0.0F, 0.0F, 1.0F};
    color_target.load_op = clear_target ? SDL_GPU_LOADOP_CLEAR : SDL_GPU_LOADOP_DONT_CARE;
    color_target.store_op = SDL_GPU_STOREOP_STORE;
    SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &color_target, 1, nullptr);
    SDL_BindGPUGraphicsPipeline(pass, pipe);
    const SDL_GPUViewport viewport{
        .x = static_cast<float>(viewport_rect.x),
        .y = static_cast<float>(viewport_rect.y),
        .w = static_cast<float>(viewport_rect.w),
        .h = static_cast<float>(viewport_rect.h),
        .min_depth = 0.0F,
        .max_depth = 1.0F,
    };
    SDL_SetGPUViewport(pass, &viewport);
    SDL_BindGPUFragmentSamplers(pass, 0, bindings.data(), static_cast<Uint32>(bindings.size()));
    SDL_PushGPUFragmentUniformData(cmd, 0, &ubo, sizeof(ubo));
    SDL_DrawGPUPrimitives(pass, kPresentTriangleVertices, 1, 0, 0);
    SDL_EndGPURenderPass(pass);
}

void DrawFullscreenPass(SDL_GPUCommandBuffer* cmd, SDL_GPUGraphicsPipeline* pipe,
                        SDL_GPUTexture* target_tex, bool clear_target,
                        const SDL_Rect& viewport_rect, SDL_GPUTexture* src_tex,
                        const PresentUbo& ubo)
{
    const std::array<SDL_GPUTextureSamplerBinding, 1> bindings = {
        {{src_tex, ActiveGpu().linear_sampler.Get()}}};
    DrawFullscreenPassBindings(cmd, pipe, target_tex, clear_target, viewport_rect, bindings, ubo);
}

PresentUbo MakePresentUbo(const SDL_Rect& src_rect, unsigned src_tex_w, unsigned src_tex_h,
                          const SDL_Rect& dst_rect, float param0) noexcept
{
    return PresentUbo{
        .src_x = static_cast<float>(src_rect.x),
        .src_y = static_cast<float>(src_rect.y),
        .src_w = static_cast<float>(src_rect.w),
        .src_h = static_cast<float>(src_rect.h),
        .tex_w = static_cast<float>(std::max(1U, src_tex_w)),
        .tex_h = static_cast<float>(std::max(1U, src_tex_h)),
        .dst_w = static_cast<float>(dst_rect.w),
        .dst_h = static_cast<float>(dst_rect.h),
        .preset = param0,
        .disp_h = static_cast<float>(std::max(1, ActiveGpu().disp_h)),
        .disp_w = static_cast<float>(std::max(1, EffectiveDisplayWidth())),
        .pad = 0.0F,
    };
}

struct PassSource
{
    SDL_GPUTexture* tex = nullptr;
    SDL_Rect rect{0, 0, 0, 0};
    unsigned tex_w = 0;
    unsigned tex_h = 0;
};

struct ShaderBlob
{
    const std::uint8_t* spv = nullptr;
    std::size_t len = 0;
};

constexpr SDL_GPUTextureFormat kPostFmt = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;

void RunSinglePostPass(SDL_GPUCommandBuffer* cmd, PostSlot slot_id, ShaderBlob blob,
                       PassSource& src, int out_w, int out_h, float param0 = 0.0F)
{
    if (out_w <= 0 || out_h <= 0 || blob.spv == nullptr)
    {
        return;
    }
    PostPassResource& slot = PostPass(slot_id);
    SDL_GPUTexture* out_tex =
        EnsurePostTarget(slot, static_cast<unsigned>(out_w), static_cast<unsigned>(out_h));
    SDL_GPUGraphicsPipeline* pipe = EnsurePostPipeline(slot, blob.spv, blob.len, kPostFmt);
    if (out_tex == nullptr || pipe == nullptr)
    {
        return;
    }
    const SDL_Rect dst{0, 0, out_w, out_h};
    DrawFullscreenPass(cmd, pipe, out_tex, false, dst, src.tex,
                       MakePresentUbo(src.rect, src.tex_w, src.tex_h, dst, param0));
    src = {out_tex, dst, static_cast<unsigned>(out_w), static_cast<unsigned>(out_h)};
}

void RunSmaaPass(SDL_GPUCommandBuffer* cmd, PassSource& src)
{
    const auto w = static_cast<unsigned>(src.rect.w);
    const auto h = static_cast<unsigned>(src.rect.h);
    const SDL_Rect dst{0, 0, src.rect.w, src.rect.h};
    SDL_GPUTexture* edge_tex = EnsurePostTarget(PostPass(PostSlot::SmaaEdge), w, h);
    SDL_GPUTexture* weight_tex = EnsurePostTarget(PostPass(PostSlot::SmaaWeight), w, h);
    SDL_GPUTexture* blend_tex = EnsurePostTarget(PostPass(PostSlot::SmaaBlend), w, h);
    SDL_GPUGraphicsPipeline* edge_pipe = EnsurePostPipeline(
        PostPass(PostSlot::SmaaEdge), kPostSmaaEdgeFragSpv, kPostSmaaEdgeFragSpvLen, kPostFmt);
    SDL_GPUGraphicsPipeline* weight_pipe =
        EnsurePostPipeline(PostPass(PostSlot::SmaaWeight), kPostSmaaWeightFragSpv,
                           kPostSmaaWeightFragSpvLen, kPostFmt);
    SDL_GPUGraphicsPipeline* blend_pipe =
        EnsurePostPipeline(PostPass(PostSlot::SmaaBlend), kPostSmaaBlendFragSpv,
                           kPostSmaaBlendFragSpvLen, kPostFmt, 2U);
    if (edge_tex == nullptr || weight_tex == nullptr || blend_tex == nullptr ||
        edge_pipe == nullptr || weight_pipe == nullptr || blend_pipe == nullptr)
    {
        return;
    }
    DrawFullscreenPass(cmd, edge_pipe, edge_tex, false, dst, src.tex,
                       MakePresentUbo(src.rect, src.tex_w, src.tex_h, dst, 0.0F));
    DrawFullscreenPass(cmd, weight_pipe, weight_tex, false, dst, edge_tex,
                       MakePresentUbo(dst, w, h, dst, 0.0F));
    const std::array<SDL_GPUTextureSamplerBinding, 2> bindings = {{
        {src.tex, ActiveGpu().linear_sampler.Get()},
        {weight_tex, ActiveGpu().linear_sampler.Get()},
    }};
    DrawFullscreenPassBindings(cmd, blend_pipe, blend_tex, false, dst, bindings,
                               MakePresentUbo(src.rect, src.tex_w, src.tex_h, dst, 0.0F));
    src = {blend_tex, dst, w, h};
}

ShaderBlob DisplayPostShader(PostFilter post) noexcept
{
    if (post == PostFilter::Crt || post == PostFilter::FxaaCrt || post == PostFilter::SmaaCrt)
    {
        return {kPostCrtFragSpv, kPostCrtFragSpvLen};
    }
    if (post == PostFilter::CrtHeavy || post == PostFilter::SmaaCrtHeavy)
    {
        return {kPostCrtHeavyFragSpv, kPostCrtHeavyFragSpvLen};
    }
    if (post == PostFilter::Ntsc)
    {
        return {kPostNtscFragSpv, kPostNtscFragSpvLen};
    }
    if (post == PostFilter::Lcd)
    {
        return {kPostLcdFragSpv, kPostLcdFragSpvLen};
    }
    return {};
}

bool RunOutputScalePass(SDL_GPUCommandBuffer* cmd, const PassSource& src,
                        SDL_GPUTexture* target_tex, SDL_GPUTextureFormat target_fmt,
                        const SDL_Rect& dst_rect, int output_filter, bool clear_target)
{
    if (output_filter == static_cast<int>(OutputFilter::Fsr1))
    {
        const auto dw = static_cast<unsigned>(dst_rect.w);
        const auto dh = static_cast<unsigned>(dst_rect.h);
        SDL_GPUTexture* easu_tex = EnsurePostTarget(PostPass(PostSlot::FsrEasu), dw, dh);
        SDL_GPUGraphicsPipeline* easu_pipe = EnsurePostPipeline(
            PostPass(PostSlot::FsrEasu), kPostFsrEasuFragSpv, kPostFsrEasuFragSpvLen, kPostFmt);
        SDL_GPUGraphicsPipeline* rcas_pipe = EnsurePostPipeline(
            PostPass(PostSlot::FsrRcas), kPostFsrRcasFragSpv, kPostFsrRcasFragSpvLen, target_fmt);
        if (easu_tex != nullptr && easu_pipe != nullptr && rcas_pipe != nullptr)
        {
            const SDL_Rect mid{0, 0, dst_rect.w, dst_rect.h};
            DrawFullscreenPass(cmd, easu_pipe, easu_tex, false, mid, src.tex,
                               MakePresentUbo(src.rect, src.tex_w, src.tex_h, mid, 0.0F));
            DrawFullscreenPass(cmd, rcas_pipe, target_tex, clear_target, dst_rect, easu_tex,
                               MakePresentUbo(mid, dw, dh, dst_rect, 0.0F));
            return true;
        }
    }
    SDL_GPUGraphicsPipeline* pipe = EnsurePresentPipeline(target_fmt);
    if (pipe == nullptr)
    {
        return false;
    }
    DrawFullscreenPass(cmd, pipe, target_tex, clear_target, dst_rect, src.tex,
                       MakePresentUbo(src.rect, src.tex_w, src.tex_h, dst_rect,
                                      static_cast<float>(output_filter)));
    return true;
}

void RunPreScalePostPasses(SDL_GPUCommandBuffer* cmd, PassSource& cur, PostFilter post)
{
    const GpuContext& g = ActiveGpu();
    const unsigned pres_scale =
        WidePresentActive() ? std::max(1U, g.wide_target_scale) : ActiveRenderScale();
    if (!g.display_rgb24 && g.aa_mode == AntiAliasMode::Ssaa2x && pres_scale > g.internal_res)
    {
        const int half_w = std::max(1, cur.rect.w / 2);
        const int half_h = std::max(1, cur.rect.h / 2);
        RunSinglePostPass(cmd, PostSlot::Downsample,
                          {kPostDownsampleFragSpv, kPostDownsampleFragSpvLen}, cur, half_w, half_h);
    }
    if (g.display_rgb24 && g.chroma_smooth)
    {
        RunSinglePostPass(cmd, PostSlot::Chroma, {kPostChromaFragSpv, kPostChromaFragSpvLen}, cur,
                          cur.rect.w, cur.rect.h);
    }
    if (!g.display_rgb24 && g.dither_setting == static_cast<int>(DitherMode::Deband))
    {
        RunSinglePostPass(cmd, PostSlot::Deband, {kPostDebandFragSpv, kPostDebandFragSpvLen}, cur,
                          cur.rect.w, cur.rect.h, static_cast<float>(pres_scale));
    }
    if (post == PostFilter::Fxaa || post == PostFilter::FxaaCrt)
    {
        RunSinglePostPass(cmd, PostSlot::Fxaa, {kPostFxaaFragSpv, kPostFxaaFragSpvLen}, cur,
                          cur.rect.w, cur.rect.h);
    }
    else if (post == PostFilter::Smaa || post == PostFilter::SmaaCrt ||
             post == PostFilter::SmaaCrtHeavy)
    {
        RunSmaaPass(cmd, cur);
    }
}

void DrawPresentPass(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* target_tex,
                     SDL_GPUTextureFormat target_fmt, SDL_GPUTexture* src_tex,
                     const SDL_Rect& src_rect, unsigned src_tex_w, unsigned src_tex_h,
                     const SDL_Rect& dst_rect)
{
    if (!ActiveGpu().linear_sampler || dst_rect.w <= 0 || dst_rect.h <= 0 || src_rect.w <= 0 ||
        src_rect.h <= 0)
    {
        BlitTexture(src_tex, src_rect, target_tex, dst_rect, true, ActiveGpu().present_linear);
        return;
    }

    const bool dbg_vram = ActiveGpu().debug_show_vram;
    const PostFilter post = dbg_vram ? PostFilter::None : ActiveGpu().post_filter;
    const int output_filter = dbg_vram ? 1 : ActiveGpu().present_shader;
    PassSource cur{src_tex, src_rect, src_tex_w, src_tex_h};

    if (!dbg_vram)
    {
        RunPreScalePostPasses(cmd, cur, post);
    }

    const ShaderBlob disp_post = DisplayPostShader(post);
    if (disp_post.spv != nullptr)
    {
        const auto dw = static_cast<unsigned>(dst_rect.w);
        const auto dh = static_cast<unsigned>(dst_rect.h);
        SDL_GPUTexture* pre_tex = EnsurePostTarget(PostPass(PostSlot::DisplayPre), dw, dh);
        SDL_GPUGraphicsPipeline* post_pipe = EnsurePostPipeline(
            PostPass(PostSlot::DisplayPost), disp_post.spv, disp_post.len, target_fmt);
        const SDL_Rect scaled_rect{0, 0, dst_rect.w, dst_rect.h};
        if (pre_tex != nullptr && post_pipe != nullptr &&
            RunOutputScalePass(cmd, cur, pre_tex, kPostFmt, scaled_rect, output_filter, false))
        {
            DrawFullscreenPass(
                cmd, post_pipe, target_tex, true, dst_rect, pre_tex,
                MakePresentUbo(scaled_rect, dw, dh, dst_rect,
                               static_cast<float>(std::max(1, EffectiveDisplayWidth()))));
            return;
        }
    }

    if (!RunOutputScalePass(cmd, cur, target_tex, target_fmt, dst_rect, output_filter, true))
    {
        BlitTexture(cur.tex, cur.rect, target_tex, dst_rect, true, ActiveGpu().present_linear);
    }
}

struct PresentSourceSpec
{
    SDL_GPUTexture* tex = nullptr;
    unsigned tex_w = 0;
    unsigned tex_h = 0;
    PresentRect full_src{};
    int disp_w = 0;
    int disp_h = 0;
    float aspect = kAspectFourThirds;
    AspectMode mode = AspectMode::FourThree;
};

void PopulateWidePresentSource(const GpuContext& gpu, PresentSourceSpec& out) noexcept
{
    const auto wscale = static_cast<int>(std::max(1U, gpu.wide_target_scale));
    out.tex = gpu.wide_target.Get();
    out.tex_w = gpu.wide_target_w;
    out.tex_h = gpu.wide_target_h;
    out.disp_w = WideLogicalWidth();
    out.full_src = {0, gpu.disp_y * wscale, out.disp_w * wscale, gpu.disp_h * wscale};
    if (gpu.disp_w > 0)
    {
        out.aspect *= static_cast<float>(out.disp_w) / static_cast<float>(gpu.disp_w);
    }
}

PresentSourceSpec ResolvePresentSource(SDL_GPUTexture* rgb24) noexcept
{
    const GpuContext& gpu = ActiveGpu();
    PresentSourceSpec out{};
    out.disp_w = gpu.disp_w;
    out.disp_h = gpu.disp_h;
    out.aspect = gpu.present_aspect_mode == AspectMode::ConsolePar
                     ? ConsoleDisplayAspect(gpu.disp_horiz, gpu.disp_v_lines, gpu.display_pal)
                     : kAspectFourThirds * (static_cast<float>(gpu.disp_horiz) / kBaseHorizRange);
    out.mode = gpu.present_aspect_mode;
    if (rgb24 != nullptr)
    {
        out.tex = rgb24;
        out.tex_w = gpu.rgb24_tex_w;
        out.tex_h = gpu.rgb24_tex_h;
        out.full_src = {0, 0, gpu.disp_w, gpu.disp_h};
        return out;
    }
    if (!gpu.debug_show_vram && WidePresentActive())
    {
        PopulateWidePresentSource(gpu, out);
        return out;
    }
    const unsigned n = ActiveRenderScale();
    const auto scale = static_cast<int>(n);
    out.tex = HasDisplayTarget() ? gpu.display_nx.Get() : gpu.vram_1x.Get();
    out.tex_w = static_cast<unsigned>(kVramWidth) * n;
    out.tex_h = static_cast<unsigned>(kVramHeight) * n;
    if (gpu.debug_show_vram)
    {
        out.full_src = {0, 0, kVramWidth * scale, kVramHeight * scale};
        out.disp_w = kVramWidth;
        out.disp_h = kVramHeight;
        out.aspect = static_cast<float>(kVramWidth) / static_cast<float>(kVramHeight);
        out.mode = AspectMode::FourThree;
        return out;
    }
    out.full_src = {gpu.disp_x * scale, gpu.disp_y * scale, gpu.disp_w * scale, gpu.disp_h * scale};
    return out;
}

void BlitDisplayToSwapchain(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* swapchain,
                            SDL_GPUTextureFormat target_fmt, Uint32 sc_w, Uint32 sc_h,
                            SDL_GPUTexture* rgb24)
{
    const PresentSourceSpec src = ResolvePresentSource(rgb24);
    const PresentLayout layout =
        ComputePresentLayout(src.mode, static_cast<int>(sc_w), static_cast<int>(sc_h), src.full_src,
                             src.disp_w, src.disp_h, src.aspect);
    const SDL_Rect src_rect{layout.src.x, layout.src.y, layout.src.w, layout.src.h};
    const SDL_Rect dst_rect{layout.dst.x, layout.dst.y, layout.dst.w, layout.dst.h};
    ActiveGpu().last_dst_rect = dst_rect;
    DrawPresentPass(cmd, swapchain, target_fmt, src.tex, src_rect, src.tex_w, src.tex_h, dst_rect);
}

void RenderSwapchainOverlay(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* swapchain)
{
    if (ActiveGpu().overlay_hooks == nullptr)
    {
        return;
    }
    ActiveGpu().overlay_hooks->OnPrepare(cmd);
    SDL_GPUColorTargetInfo target{};
    target.texture = swapchain;
    target.load_op = SDL_GPU_LOADOP_LOAD;
    target.store_op = SDL_GPU_STOREOP_STORE;
    SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &target, 1, nullptr);
    ActiveGpu().overlay_hooks->OnRender(cmd, pass);
    SDL_EndGPURenderPass(pass);
}

void PresentToSwapchain(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* swapchain,
                        SDL_GPUTextureFormat target_fmt, Uint32 sc_w, Uint32 sc_h,
                        SDL_GPUTexture* rgb24)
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
        BlitDisplayToSwapchain(cmd, swapchain, target_fmt, sc_w, sc_h, rgb24);
    }
    RenderSwapchainOverlay(cmd, swapchain);
}

SDL_GPUTexture* PrepareFrameTargets(bool flush_pending, bool need_rgb24 = true)
{
    if (flush_pending)
    {
        Draw_FlushBuffer();
    }
    ApplyPendingInternalRes();
    ApplyPendingDisplaySettings();
    if (ActiveGpu().overlay_hooks != nullptr)
    {
        ActiveGpu().overlay_hooks->OnFrame();
        ApplyPendingInternalRes();
        ApplyPendingDisplaySettings();
    }
    return (need_rgb24 && ActiveGpu().disp_on && ActiveGpu().display_rgb24 &&
            !ActiveGpu().debug_show_vram)
               ? PrepareRgb24()
               : nullptr;
}

unsigned char* AllocRgb888Region(SDL_GPUTexture* tex, int x, int y, int w, int h,
                                 bool swap_rb = false)
{
    if (!ActiveGpu().device || tex == nullptr || w <= 0 || h <= 0)
    {
        return nullptr;
    }
    const std::size_t pixels = static_cast<std::size_t>(w) * static_cast<std::size_t>(h);
    core::UniqueMalloc<unsigned char> out =
        core::MakeUniqueMalloc<unsigned char>(pixels * kRgb24BytesPerPixel);
    std::vector<std::uint8_t> rgba(pixels * kRgbaBytesPerPixel);
    if (!out || !DownloadTextureRegion(tex, x, y, w, h, rgba.data()))
    {
        return nullptr;
    }
    const std::size_t r_idx = swap_rb ? 2U : 0U;
    const std::size_t b_idx = swap_rb ? 0U : 2U;
    unsigned char* dst = out.get();
    for (std::size_t i = 0; i < pixels; ++i)
    {
        const std::size_t src_off = i * kRgbaBytesPerPixel;
        const std::size_t dst_off = i * kRgb24BytesPerPixel;
        dst[dst_off] = rgba[src_off + r_idx];
        dst[dst_off + 1U] = rgba[src_off + 1U];
        dst[dst_off + 2U] = rgba[src_off + b_idx];
    }
    return out.release();
}

bool IsBgraFormat(SDL_GPUTextureFormat format) noexcept
{
    return format == SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM ||
           format == SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM_SRGB;
}

SDL_GPUTexture* EnsureCompositeTexture(unsigned w, unsigned h, SDL_GPUTextureFormat format)
{
    if (!ActiveGpu().device || w == 0U || h == 0U || format == SDL_GPU_TEXTUREFORMAT_INVALID)
    {
        return nullptr;
    }
    if (ActiveGpu().composite_tex && ActiveGpu().composite_tex_w == w &&
        ActiveGpu().composite_tex_h == h && ActiveGpu().composite_tex_format == format)
    {
        return ActiveGpu().composite_tex.Get();
    }
    SDL_GPUDevice* dev = ActiveGpu().device.get();
    ActiveGpu().composite_tex.Reset(
        dev, CreateTexture2D(dev, w, h, format,
                             SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER));
    ActiveGpu().composite_tex_w = ActiveGpu().composite_tex ? w : 0U;
    ActiveGpu().composite_tex_h = ActiveGpu().composite_tex ? h : 0U;
    ActiveGpu().composite_tex_format =
        ActiveGpu().composite_tex ? format : SDL_GPU_TEXTUREFORMAT_INVALID;
    return ActiveGpu().composite_tex.Get();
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

bool HasVisibleSwapchain() noexcept
{
    if (!ActiveGpu().window_claim || ActiveGpu().window == nullptr ||
        !frontend::IsHostWindowVisible())
    {
        return false;
    }
    const SDL_WindowFlags wflags = SDL_GetWindowFlags(ActiveGpu().window);
    return (wflags & (SDL_WINDOW_HIDDEN | SDL_WINDOW_MINIMIZED)) == 0U;
}

void PresentToVisibleSwapchain(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* rgb24)
{
    SDL_GPUTexture* swapchain = nullptr;
    Uint32 sc_w = 0;
    Uint32 sc_h = 0;
    const std::uint64_t acquire_start = SDL_GetPerformanceCounter();
    const bool acquired =
        SDL_WaitAndAcquireGPUSwapchainTexture(cmd, ActiveGpu().window, &swapchain, &sc_w, &sc_h);
    ActiveGpu().acquire_wait_ticks = SDL_GetPerformanceCounter() - acquire_start;
    if (!acquired)
    {
        if (!ActiveGpu().swapchain_acquire_warned)
        {
            ActiveGpu().swapchain_acquire_warned = true;
            core::Log::Warn("psyz", "SDL_WaitAndAcquireGPUSwapchainTexture failed: {}",
                            SDL_GetError());
        }
        return;
    }
    if (swapchain != nullptr)
    {
        const SDL_GPUTextureFormat sc_fmt =
            SDL_GetGPUSwapchainTextureFormat(ActiveGpu().device.get(), ActiveGpu().window);
        PresentToSwapchain(cmd, swapchain, sc_fmt, sc_w, sc_h, rgb24);
    }
}

}

void PresentFrame(bool flush_pending)
{
    ActiveGpu().acquire_wait_ticks = 0;
    if (!ActiveGpu().device && !InitPlatform())
    {
        return;
    }
    if (frontend::IsHostInBackground())
    {
        ActiveGpu().finish_time = SDL_GetPerformanceCounter();
        return;
    }
    const bool visible = HasVisibleSwapchain();
    SDL_GPUTexture* rgb24 = PrepareFrameTargets(flush_pending, visible);
    if (visible)
    {
        SDL_GPUCommandBuffer* cmd = AcquireCmd();
        if (cmd == nullptr)
        {
            return;
        }
        PresentToVisibleSwapchain(cmd, rgb24);
    }
    UpdateFlashDamping();
    if (ActiveGpu().frame_batches > 0U || ActiveGpu().frame_triangles > 0U)
    {
        ActiveGpu().last_batches = ActiveGpu().frame_batches;
        ActiveGpu().last_triangles = ActiveGpu().frame_triangles;
        ActiveGpu().last_hazard_flushes = ActiveGpu().frame_hazard_flushes;
    }
    ActiveGpu().frame_batches = 0;
    ActiveGpu().frame_triangles = 0;
    ActiveGpu().frame_hazard_flushes = 0;
    ActiveGpu().finish_time = SDL_GetPerformanceCounter();
    // Only submit if a visible swapchain or GPU draw batches actually acquired a command buffer.
    if (ActiveGpu().cmd != nullptr)
    {
        SubmitFrame();
    }
}

}

namespace
{
constexpr Uint64 kPausedFallbackNs = 16666667ULL;
}

using namespace gpu_detail;

void PresentDisplay(bool flush_pending)
{
    BOF3_ZONE_SCOPED_N("GPU::PresentDisplay");
    if (ConsumeHostTimingReset(TimingResetConsumer::Gpu))
    {
        ActiveGpu().last_frame_time = SDL_GetPerformanceCounter();
        ActiveGpu().finish_time = ActiveGpu().last_frame_time;
        if (ActiveGpu().init_ok)
        {
            ConfigureVSync(ActiveGpu().target_fps);
        }
    }
    const std::uint64_t draw_start = SDL_GetPerformanceCounter();
    PresentFrame(flush_pending);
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
    // finish_time stays stale when PresentFrame bails early; count that frame as zero.
    const std::uint64_t finish = std::max(draw_start, ActiveGpu().finish_time);
    const std::uint64_t draw_ticks = finish - draw_start;
    ActiveGpu().stats.last_draw_time_us =
        to_us(0U, draw_ticks - std::min(draw_ticks, ActiveGpu().acquire_wait_ticks));
    ActiveGpu().stats.target_frame_time_us = ActiveGpu().target_frame_us;
    ++ActiveGpu().stats.total_frames;
    ActiveGpu().stats.using_driver_vsync = ActiveGpu().use_driver_vsync;
    ActiveGpu().last_frame_time = end;
}

void PresentPausedFrame()
{
    PresentDisplay(false);
    if (!ActiveGpu().use_driver_vsync)
    {
        SDL_DelayPrecise(kPausedFallbackNs);
    }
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
    if (ActiveGpu().window_claim && ActiveGpu().window != nullptr)
    {
        const SDL_GPUTextureFormat sc_fmt =
            SDL_GetGPUSwapchainTextureFormat(ActiveGpu().device.get(), ActiveGpu().window);
        if (sc_fmt != SDL_GPU_TEXTUREFORMAT_INVALID)
        {
            fmt = sc_fmt;
        }
    }
    return true;
}

PresentLayout ComputePresentLayout(AspectMode mode, int win_w, int win_h, PresentRect full_src,
                                   int disp_w, int disp_h, float display_aspect) noexcept
{
    if (mode == AspectMode::Stretch)
    {
        return {full_src, {0, 0, win_w, win_h}};
    }
    if (mode == AspectMode::Integer)
    {
        return {full_src,
                gpu_detail::IntegerRectInWindow(win_w, win_h, disp_w, disp_h, display_aspect)};
    }
    if (mode == AspectMode::Crop16x9)
    {
        return gpu_detail::Crop16x9Layout(win_w, win_h, full_src, display_aspect);
    }
    return {full_src, gpu_detail::FitRectToWindow(display_aspect, win_w, win_h)};
}

float ConsoleDisplayAspect(int disp_horiz, int disp_v_lines, bool is_pal) noexcept
{
    const float active_h = is_pal ? kPalActiveHorizRange : kNtscActiveHorizRange;
    const float active_v = is_pal ? kPalVisibleLines : kNtscVisibleLines;
    const float h = disp_horiz > 0 ? static_cast<float>(disp_horiz) : kBaseHorizRange;
    const float v = disp_v_lines > 0 ? static_cast<float>(disp_v_lines) : active_v;
    return kAspectFourThirds * (h / active_h) * (active_v / v);
}

unsigned char* AllocVramDump(int& width, int& height)
{
    return PsxBackend_VideoAllocVramDump(&width, &height);
}

unsigned char* AllocCapturedFrame(int& width, int& height)
{
    return PsxBackend_VideoAllocCapturedFrame(&width, &height);
}

namespace
{
unsigned char* CapturePresentedTarget(int width, int height, SDL_GPUTextureFormat fmt, bool bgra)
{
    SDL_GPUTexture* target =
        EnsureCompositeTexture(static_cast<unsigned>(width), static_cast<unsigned>(height), fmt);
    if (target == nullptr)
    {
        return nullptr;
    }
    SDL_GPUTexture* rgb24 = PrepareFrameTargets(true);
    SDL_GPUCommandBuffer* cmd = AcquireCmd();
    if (cmd == nullptr)
    {
        return nullptr;
    }
    PresentToSwapchain(cmd, target, fmt, static_cast<Uint32>(width), static_cast<Uint32>(height),
                       rgb24);
    SubmitCmdAndWait();
    return AllocRgb888Region(target, 0, 0, width, height, bgra);
}
} // namespace

unsigned char* AllocCapturedCompositeFrame(int& width, int& height)
{
    int cap_w = 0;
    int cap_h = 0;
    SDL_GPUTextureFormat fmt = SDL_GPU_TEXTUREFORMAT_INVALID;
    if (!ActiveGpu().device || ActiveGpu().overlay_hooks == nullptr ||
        !ResolveCompositeTargetParams(cap_w, cap_h, fmt))
    {
        return AllocCapturedFrame(width, height);
    }
    if (unsigned char* out = CapturePresentedTarget(cap_w, cap_h, fmt, IsBgraFormat(fmt)))
    {
        width = cap_w;
        height = cap_h;
        return out;
    }
    return AllocCapturedFrame(width, height);
}

unsigned char* AllocCapturedPresentFrame(int width, int height)
{
    if (!ActiveGpu().device || width <= 0 || height <= 0)
    {
        return nullptr;
    }
    return CapturePresentedTarget(width, height, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, false);
}

}

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    using namespace frontend::gpu_detail;

    unsigned char* PsxBackend_VideoAllocVramDump(int* w, int* h)
    {
        Draw_FlushBuffer();
        *w = kVramWidth;
        *h = kVramHeight;
        return AllocRgb888Region(ActiveGpu().vram_1x.Get(), 0, 0, kVramWidth, kVramHeight);
    }

    unsigned char* PsxBackend_VideoAllocCapturedFrame(int* w, int* h)
    {
        Draw_FlushBuffer();
        if (ActiveGpu().display_rgb24)
        {
            *w = ActiveGpu().disp_w;
            *h = ActiveGpu().disp_h;
            return AllocRgb24Region(ActiveGpu().disp_x, ActiveGpu().disp_y, *w, *h);
        }
        if (WidePresentActive())
        {
            const int wn = static_cast<int>(std::max(1U, ActiveGpu().wide_target_scale));
            *w = WideLogicalWidth() * wn;
            *h = ActiveGpu().disp_h * wn;
            return AllocRgb888Region(ActiveGpu().wide_target.Get(), 0, ActiveGpu().disp_y * wn, *w,
                                     *h);
        }
        const unsigned n = ActiveRenderScale();
        *w = ActiveGpu().disp_w * static_cast<int>(n);
        *h = ActiveGpu().disp_h * static_cast<int>(n);
        SDL_GPUTexture* src =
            HasDisplayTarget() ? ActiveGpu().display_nx.Get() : ActiveGpu().vram_1x.Get();
        return AllocRgb888Region(src, ActiveGpu().disp_x * static_cast<int>(n),
                                 ActiveGpu().disp_y * static_cast<int>(n), *w, *h);
    }
}
// NOLINTEND(readability-identifier-naming)
