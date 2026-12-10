#include "frontend/shaders/psx_spv.h"
#include "frontend/video_sdl3.h"
#include "gpu_sdl3_internal.h"
#include <SDL3/SDL_gpu.h>
#include <SDL3/SDL_rect.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>

namespace frontend
{
namespace gpu_detail
{
namespace
{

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

bool TryRunFsr1Pass(SDL_GPUCommandBuffer* cmd, const PassSource& src, SDL_GPUTexture* target_tex,
                    SDL_GPUTextureFormat target_fmt, const SDL_Rect& dst_rect, bool clear_target)
{
    const auto dw = static_cast<unsigned>(dst_rect.w);
    const auto dh = static_cast<unsigned>(dst_rect.h);
    SDL_GPUTexture* easu_tex = EnsurePostTarget(PostPass(PostSlot::FsrEasu), dw, dh);
    SDL_GPUGraphicsPipeline* easu_pipe = EnsurePostPipeline(
        PostPass(PostSlot::FsrEasu), kPostFsrEasuFragSpv, kPostFsrEasuFragSpvLen, kPostFmt);
    SDL_GPUGraphicsPipeline* rcas_pipe = EnsurePostPipeline(
        PostPass(PostSlot::FsrRcas), kPostFsrRcasFragSpv, kPostFsrRcasFragSpvLen, target_fmt);
    if (easu_tex == nullptr || easu_pipe == nullptr || rcas_pipe == nullptr)
    {
        return false;
    }
    const SDL_Rect mid{0, 0, dst_rect.w, dst_rect.h};
    DrawFullscreenPass(cmd, easu_pipe, easu_tex, false, mid, src.tex,
                       MakePresentUbo(src.rect, src.tex_w, src.tex_h, mid, 0.0F));
    DrawFullscreenPass(cmd, rcas_pipe, target_tex, clear_target, dst_rect, easu_tex,
                       MakePresentUbo(mid, dw, dh, dst_rect, 0.0F));
    return true;
}

bool RunOutputScalePass(SDL_GPUCommandBuffer* cmd, const PassSource& src,
                        SDL_GPUTexture* target_tex, SDL_GPUTextureFormat target_fmt,
                        const SDL_Rect& dst_rect, int output_filter, bool clear_target)
{
    if (output_filter == static_cast<int>(OutputFilter::Fsr1) &&
        TryRunFsr1Pass(cmd, src, target_tex, target_fmt, dst_rect, clear_target))
    {
        return true;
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

bool ApplyPostFilters(SDL_GPUCommandBuffer* cmd, PassSource& cur, SDL_GPUTexture* target_tex,
                      SDL_GPUTextureFormat target_fmt, const SDL_Rect& dst_rect, PostFilter post,
                      int output_filter)
{
    RunPreScalePostPasses(cmd, cur, post);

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
            return true;
        }
    }

    return output_filter == static_cast<int>(OutputFilter::Fsr1) &&
           TryRunFsr1Pass(cmd, cur, target_tex, target_fmt, dst_rect, true);
}

}
}

void RegisterPostFilters() noexcept
{
    gpu_detail::ActiveGpu().post_filter_fn = &gpu_detail::ApplyPostFilters;
}

}
