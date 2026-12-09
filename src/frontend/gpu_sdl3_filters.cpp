#include "frontend/shaders/psx_spv.h"
#include "frontend/video_sdl3.h"
#include "gpu_sdl3_internal.h"
#include <SDL3/SDL_gpu.h>
#include <SDL3/SDL_rect.h>

#include <algorithm>

namespace frontend
{
namespace gpu_detail
{
namespace
{

void RunFxaaPass(SDL_GPUCommandBuffer* cmd, PassSource& src)
{
    constexpr SDL_GPUTextureFormat kPostFmt = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    SDL_GPUTexture* fxaa_tex =
        EnsurePostTarget(ActiveGpu().post_fxaa, static_cast<unsigned>(src.rect.w),
                         static_cast<unsigned>(src.rect.h));
    SDL_GPUGraphicsPipeline* fxaa_pipe =
        EnsurePostPipeline(ActiveGpu().post_fxaa, kPostFxaaFragSpv, kPostFxaaFragSpvLen, kPostFmt);
    if (fxaa_tex == nullptr || fxaa_pipe == nullptr)
    {
        return;
    }
    const SDL_Rect fxaa_dst{0, 0, src.rect.w, src.rect.h};
    DrawFullscreenPass(cmd, fxaa_pipe, fxaa_tex, false, fxaa_dst, src.tex,
                       MakePresentUbo(src.rect, src.tex_w, src.tex_h, fxaa_dst, 0.0F));
    src = {fxaa_tex, fxaa_dst, static_cast<unsigned>(fxaa_dst.w),
           static_cast<unsigned>(fxaa_dst.h)};
}

bool TryRunCrtPass(SDL_GPUCommandBuffer* cmd, const PassSource& src, SDL_GPUTexture* target_tex,
                   SDL_GPUTextureFormat target_fmt, const SDL_Rect& dst_rect, int output_filter)
{
    constexpr SDL_GPUTextureFormat kPostFmt = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    SDL_GPUTexture* crt_in_tex = EnsurePostTarget(
        ActiveGpu().post_crt, static_cast<unsigned>(dst_rect.w), static_cast<unsigned>(dst_rect.h));
    SDL_GPUGraphicsPipeline* scale_pipe = EnsurePresentPipeline(kPostFmt);
    SDL_GPUGraphicsPipeline* crt_pipe =
        EnsurePostPipeline(ActiveGpu().post_crt, kPostCrtFragSpv, kPostCrtFragSpvLen, target_fmt);
    if (crt_in_tex == nullptr || scale_pipe == nullptr || crt_pipe == nullptr)
    {
        return false;
    }
    const SDL_Rect scaled_rect{0, 0, dst_rect.w, dst_rect.h};
    DrawFullscreenPass(cmd, scale_pipe, crt_in_tex, false, scaled_rect, src.tex,
                       MakePresentUbo(src.rect, src.tex_w, src.tex_h, scaled_rect,
                                      static_cast<float>(output_filter)));
    DrawFullscreenPass(cmd, crt_pipe, target_tex, true, dst_rect, crt_in_tex,
                       MakePresentUbo(scaled_rect, static_cast<unsigned>(dst_rect.w),
                                      static_cast<unsigned>(dst_rect.h), dst_rect,
                                      static_cast<float>(std::max(1, EffectiveDisplayWidth()))));
    return true;
}

bool ApplyPostFilters(SDL_GPUCommandBuffer* cmd, PassSource& cur, SDL_GPUTexture* target_tex,
                      SDL_GPUTextureFormat target_fmt, const SDL_Rect& dst_rect, PostFilter post,
                      int output_filter)
{
    if (post == PostFilter::Fxaa || post == PostFilter::FxaaCrt)
    {
        RunFxaaPass(cmd, cur);
    }
    return (post == PostFilter::Crt || post == PostFilter::FxaaCrt) &&
           TryRunCrtPass(cmd, cur, target_tex, target_fmt, dst_rect, output_filter);
}

}
}

void RegisterPostFilters() noexcept
{
    gpu_detail::ActiveGpu().post_filter_fn = &gpu_detail::ApplyPostFilters;
}

}
