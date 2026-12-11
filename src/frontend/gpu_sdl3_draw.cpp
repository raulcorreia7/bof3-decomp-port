#include "psx/video.h"

#include "core/bits.h"
#include "core/math.h"
#include "core/profile.h"
#include "frontend/video_sdl3.h"
#include "gpu_sdl3_internal.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <utility>

namespace frontend::gpu_detail
{
namespace
{
struct BatchTargetSpec
{
    SDL_GPUTexture* target = nullptr;
    SDL_GPUTexture* dst_tex = nullptr;
    SDL_GPUTexture* msaa_target = nullptr;
    bool* msaa_dirty = nullptr;
    unsigned scale = 1U;
    int offset_x_extra = 0;
    int target_w = kVramWidth;
    int target_h = kVramHeight;
    SDL_Rect scissor_1x{0, 0, 0, 0};
    bool use_upscaled = false;
    bool canonical = false;
};

std::uint32_t DitherOverrideBits() noexcept
{
    const int mode = ActiveGpu().dither_setting;
    if (mode == static_cast<int>(DitherMode::Off))
    {
        return 1U;
    }
    if (mode == static_cast<int>(DitherMode::On))
    {
        return 2U;
    }
    return 0U;
}

void PushFragUniforms(SDL_GPUCommandBuffer* cmd, unsigned dither_scale, int tex_scale,
                      const SDL_Rect& texel_rect, bool canonical, bool use_msaa, int offset_x_extra)
{
    constexpr std::uint32_t kTex3dFilterMask = 3U;
    constexpr std::uint32_t kTexScaleMask = 7U;
    constexpr unsigned kTexScaleShift = 3U;
    constexpr unsigned kDitherShift = 6U;
    constexpr std::uint32_t kMsaaFlagBit = 1U << 8U;
    constexpr unsigned kDitherOffShift = 9U;
    constexpr unsigned kTexPolicyShift = 11U;
    const std::uint32_t dither_off_x = static_cast<std::uint32_t>(offset_x_extra) & kTwoBitMask;
    const std::uint32_t tex_policy =
        static_cast<std::uint32_t>(ActiveGpu().texture_policy) & kTwoBitMask;
    const std::uint32_t shader_flags =
        canonical
            ? 0U
            : ((ActiveGpu().color_24bit ? 1U : 0U) |
               ((static_cast<std::uint32_t>(ActiveGpu().tex_3d_filter) & kTex3dFilterMask) << 1U) |
               ((static_cast<std::uint32_t>(tex_scale) & kTexScaleMask) << kTexScaleShift) |
               (DitherOverrideBits() << kDitherShift) | (use_msaa ? kMsaaFlagBit : 0U) |
               (dither_off_x << kDitherOffShift) | (tex_policy << kTexPolicyShift));
    const FragUbo fubo{
        .set_mask = ActiveGpu().set_mask ? 1U : 0U,
        .check_mask = ActiveGpu().check_mask ? 1U : 0U,
        .flags = shader_flags,
        .dither_scale = dither_scale,
        .tex_origin_u = texel_rect.x,
        .tex_origin_v = texel_rect.y,
        .tex_width = texel_rect.w,
        .tex_height = texel_rect.h,
    };
    SDL_PushGPUFragmentUniformData(cmd, 0, &fubo, sizeof(fubo));
}

void PushVertexUniforms(SDL_GPUCommandBuffer* cmd, const BatchTargetSpec& spec, bool use_msaa)
{
    constexpr float kHalfPixel = 0.5F;
    const float grid_x =
        static_cast<float>(ActiveGpu().grid_dst_w) / static_cast<float>(ActiveGpu().grid_src_w);
    const auto rscale = static_cast<float>(spec.scale);
    const float half_x = kHalfPixel / (rscale * grid_x);
    const float half_y = kHalfPixel / rscale;
    const VertexUbo vubo{
        .draw_offset_x = static_cast<float>(ActiveGpu().draw_offset_x + spec.offset_x_extra),
        .draw_offset_y = static_cast<float>(ActiveGpu().draw_offset_y),
        .half_pixel_x = half_x,
        .half_pixel_y = half_y,
        .target_width = static_cast<float>(spec.target_w),
        .target_height = static_cast<float>(spec.target_h),
        .poly_shift_x = use_msaa ? 0.0F : half_x,
        .poly_shift_y = use_msaa ? 0.0F : half_y,
    };
    SDL_PushGPUVertexUniformData(cmd, 0, &vubo, sizeof(vubo));
}

void BindFragmentTextures(SDL_GPURenderPass* pass, SDL_GPUTexture* dst_tex,
                          SDL_GPUTexture* upscaled_tex)
{
    SDL_GPUTexture* slot2 = upscaled_tex != nullptr ? upscaled_tex : ActiveGpu().vram_sample.Get();
    const std::array<SDL_GPUTextureSamplerBinding, 3> samplers = {{
        {ActiveGpu().vram_sample.Get(), ActiveGpu().sampler.Get()},
        {dst_tex, ActiveGpu().sampler.Get()},
        {slot2, ActiveGpu().sampler.Get()},
    }};
    SDL_BindGPUFragmentSamplers(pass, 0, samplers.data(), static_cast<Uint32>(samplers.size()));
}

void EmitUpscaledBatchRuns(SDL_GPURenderPass* pass, SDL_GPUCommandBuffer* cmd,
                           const BatchTargetSpec& spec, bool use_msaa)
{
    SDL_GPUTexture* bound_tex = nullptr;
    bool bound_any = false;
    for (const BatchTexRun& run : ActiveGpu().batch_tex_runs)
    {
        if (!bound_any || run.tex != bound_tex)
        {
            BindFragmentTextures(pass, spec.dst_tex, run.tex);
            bound_tex = run.tex;
            bound_any = true;
        }
        PushFragUniforms(cmd, spec.scale, run.scale, run.texel_rect, spec.canonical, use_msaa,
                         spec.offset_x_extra);
        SDL_DrawGPUIndexedPrimitives(pass, run.index_count, 1, run.first_index, 0, 0);
    }
}

void SeedMsaaTargetIfDirty(SDL_GPUCommandBuffer* cmd, const BatchTargetSpec& spec)
{
    if (spec.msaa_target == nullptr || spec.msaa_dirty == nullptr || !*spec.msaa_dirty ||
        !ActiveGpu().msaa_seed_pipe)
    {
        return;
    }
    const auto w = static_cast<float>(spec.target_w) * static_cast<float>(spec.scale);
    const auto h = static_cast<float>(spec.target_h) * static_cast<float>(spec.scale);
    SDL_GPUColorTargetInfo target{};
    target.texture = spec.msaa_target;
    target.load_op = SDL_GPU_LOADOP_DONT_CARE;
    target.store_op = SDL_GPU_STOREOP_STORE;
    SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &target, 1, nullptr);
    SDL_BindGPUGraphicsPipeline(pass, ActiveGpu().msaa_seed_pipe.Get());
    const SDL_GPUViewport vp{0.0F, 0.0F, w, h, 0.0F, 1.0F};
    SDL_SetGPUViewport(pass, &vp);
    const SDL_GPUTextureSamplerBinding binding{spec.target, ActiveGpu().sampler.Get()};
    SDL_BindGPUFragmentSamplers(pass, 0, &binding, 1);
    const PresentUbo ubo{0.0F, 0.0F, w, h, w, h, w, h, 1.0F, h, w, 0.0F};
    SDL_PushGPUFragmentUniformData(cmd, 0, &ubo, sizeof(ubo));
    SDL_DrawGPUPrimitives(pass, kPresentTriangleVertices, 1, 0, 0);
    SDL_EndGPURenderPass(pass);
    *spec.msaa_dirty = false;
}

void DrawBatchToTarget(SDL_GPUCommandBuffer* cmd, const BatchTargetSpec& spec)
{
    const bool use_msaa = spec.msaa_target != nullptr && ActiveGpu().psx_msaa_pipe;
    if (use_msaa)
    {
        SeedMsaaTargetIfDirty(cmd, spec);
    }
    const float grid_x =
        static_cast<float>(ActiveGpu().grid_dst_w) / static_cast<float>(ActiveGpu().grid_src_w);
    const auto rscale = static_cast<float>(spec.scale);
    const SDL_GPUViewport viewport{
        .x = static_cast<float>(ActiveGpu().draw_offset_x + spec.offset_x_extra) * rscale *
             (1.0F - grid_x),
        .y = 0.0F,
        .w = static_cast<float>(spec.target_w) * rscale * grid_x,
        .h = static_cast<float>(spec.target_h) * rscale,
        .min_depth = 0.0F,
        .max_depth = 1.0F,
    };
    const SDL_Rect scissor = ScaleRect(spec.scissor_1x, spec.scale);
    SDL_GPUColorTargetInfo color_target{};
    color_target.texture = use_msaa ? spec.msaa_target : spec.target;
    color_target.resolve_texture = use_msaa ? spec.target : nullptr;
    color_target.load_op = SDL_GPU_LOADOP_LOAD;
    color_target.store_op = use_msaa ? SDL_GPU_STOREOP_RESOLVE_AND_STORE : SDL_GPU_STOREOP_STORE;

    SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &color_target, 1, nullptr);
    SDL_BindGPUGraphicsPipeline(pass, use_msaa ? ActiveGpu().psx_msaa_pipe.Get()
                                               : ActiveGpu().psx_pipe.Get());
    SDL_SetGPUViewport(pass, &viewport);
    SDL_SetGPUScissor(pass, &scissor);

    const SDL_GPUBufferBinding vb{ActiveGpu().vbuf.Get(), 0};
    const SDL_GPUBufferBinding ib{ActiveGpu().ibuf.Get(), 0};
    SDL_BindGPUVertexBuffers(pass, 0, &vb, 1);
    SDL_BindGPUIndexBuffer(pass, &ib, SDL_GPU_INDEXELEMENTSIZE_16BIT);
    PushVertexUniforms(cmd, spec, use_msaa);

    if (spec.use_upscaled && !ActiveGpu().batch_tex_runs.empty())
    {
        EmitUpscaledBatchRuns(pass, cmd, spec, use_msaa);
    }
    else
    {
        BindFragmentTextures(pass, spec.dst_tex, nullptr);
        PushFragUniforms(cmd, spec.scale, 0, {0, 0, 0, 0}, spec.canonical, use_msaa,
                         spec.offset_x_extra);
        SDL_DrawGPUIndexedPrimitives(pass, static_cast<Uint32>(ActiveGpu().index_count), 1, 0, 0,
                                     0);
    }
    SDL_EndGPURenderPass(pass);
}

bool RectsIntersectWrappedX(const SDL_Rect& rect, const SDL_Rect& area)
{
    if (RectsIntersect(rect, area))
    {
        return true;
    }
    if (rect.x + rect.w > kVramWidth)
    {
        return RectsIntersect({0, rect.y, rect.x + rect.w - kVramWidth, rect.h}, area);
    }
    return false;
}

bool PrimSamplesRect(std::uint16_t tpage, std::uint16_t clut, const SDL_Rect& area)
{
    if (area.w <= 0 || area.h <= 0)
    {
        return false;
    }
    constexpr int kPageUnitW = 64;
    constexpr int kPageH = 256;
    constexpr int kClutUnitX = 16;
    constexpr int kClutMaskX = 63;
    constexpr int kClutMaskY = 511;
    constexpr unsigned kBppShift = 7U;
    constexpr unsigned kPageYShift = 4U;
    constexpr unsigned kClutYShift = 6U;
    constexpr int kClut4Colors = 16;
    constexpr int kClut8Colors = 256;

    const int bpp = std::min(static_cast<int>((tpage >> kBppShift) & 3U), 2);
    const SDL_Rect page{static_cast<int>(tpage & 0xFU) * kPageUnitW,
                        static_cast<int>((tpage >> kPageYShift) & 1U) * kPageH,
                        kPageUnitW << static_cast<unsigned>(bpp), kPageH};
    if (RectsIntersectWrappedX(page, area))
    {
        return true;
    }
    if (bpp < 2)
    {
        const SDL_Rect pal{static_cast<int>(clut & kClutMaskX) * kClutUnitX,
                           static_cast<int>((clut >> kClutYShift) & kClutMaskY),
                           bpp != 0 ? kClut8Colors : kClut4Colors, 1};
        return RectsIntersectWrappedX(pal, area);
    }
    return false;
}

SDL_Rect VerticesBoundsInClip(const GpuVertex* verts, std::size_t count, int offset_x_extra,
                              const SDL_Rect& clip)
{
    int min_x = verts[0].x + ActiveGpu().draw_offset_x + offset_x_extra;
    int max_x = min_x;
    int min_y = verts[0].y + ActiveGpu().draw_offset_y;
    int max_y = min_y;
    for (std::size_t i = 1; i < count; ++i)
    {
        const int vx = verts[i].x + ActiveGpu().draw_offset_x + offset_x_extra;
        const int vy = verts[i].y + ActiveGpu().draw_offset_y;
        min_x = std::min(min_x, vx);
        max_x = std::max(max_x, vx);
        min_y = std::min(min_y, vy);
        max_y = std::max(max_y, vy);
    }
    const SDL_Rect raw{min_x, min_y, max_x - min_x + 1, max_y - min_y + 1};
    SDL_Rect clipped{};
    if (!SDL_GetRectIntersection(&raw, &clip, &clipped))
    {
        return {0, 0, 0, 0};
    }
    return clipped;
}

SDL_Rect VerticesBounds(const GpuVertex* verts, std::size_t count)
{
    return VerticesBoundsInClip(verts, count, 0, ActiveGpu().scissor);
}

SDL_Rect WideVerticesBounds(const GpuVertex* verts, std::size_t count)
{
    const int extra = psx::WidescreenHostExtraCols();
    if (extra <= 0 || !IsMainDisplayScissor(ActiveGpu().scissor))
    {
        return {0, 0, 0, 0};
    }
    return VerticesBoundsInClip(verts, count, extra, WideScissorRect(ActiveGpu().scissor, extra));
}

SDL_Rect ActiveLineClipRect() noexcept
{
    const int extra = psx::WidescreenHostExtraCols();
    if (extra > 0 && IsFullWidthMainDisplayScissor(ActiveGpu().scissor))
    {
        return {-extra, ActiveGpu().scissor.y, WideLogicalWidth(), ActiveGpu().scissor.h};
    }
    return ActiveGpu().scissor;
}

void FlushForHazard(bool is_textured, bool is_semi, std::uint16_t tpage, std::uint16_t clut,
                    const SDL_Rect& box, const SDL_Rect& wide_box, std::size_t need_verts,
                    std::size_t need_indices)
{
    const bool overflow = ActiveGpu().vertex_count + need_verts > kMaxVertices ||
                          ActiveGpu().index_count + need_indices > kMaxIndices;
    const bool tex_hazard = is_textured && PrimSamplesRect(tpage, clut, ActiveGpu().pending_box);
    const bool blend_hazard = (is_semi || ActiveGpu().check_mask) &&
                              (RectsIntersect(box, ActiveGpu().pending_box) ||
                               (psx::WidescreenHostExtraCols() > 0 &&
                                RectsIntersect(wide_box, ActiveGpu().wide_pending_box)));
    if (overflow || tex_hazard || blend_hazard)
    {
        if (tex_hazard || blend_hazard)
        {
            ++ActiveGpu().frame_hazard_flushes;
        }
        Draw_FlushBuffer();
    }
}

void TrackFlashPrimitive(const GpuVertex* verts, std::size_t n_verts, bool is_textured,
                         const SDL_Rect& box)
{
    if (!ActiveGpu().flash_reduction || n_verts == 0U || is_textured)
    {
        return;
    }
    const int disp_area = std::max(1, ActiveGpu().disp_w * ActiveGpu().disp_h);
    if ((box.w * box.h) * 2 < disp_area)
    {
        return;
    }
    constexpr int kChannels = 3;
    constexpr int kFlashThreshold = 216;
    constexpr float kMaxChannel = 255.0F;
    const int luma = (static_cast<int>(verts[0].r) + static_cast<int>(verts[0].g) +
                      static_cast<int>(verts[0].b)) /
                     kChannels;
    if (luma >= kFlashThreshold)
    {
        const float peak = static_cast<float>(luma) / kMaxChannel;
        ActiveGpu().frame_flash_peak = std::max(ActiveGpu().frame_flash_peak, peak);
    }
}

void AppendVertices(const GpuVertex* verts, std::size_t n_verts, const std::uint16_t* idx,
                    std::size_t n_idx, bool is_textured, bool is_semi, const SDL_Rect& box,
                    const SDL_Rect& wide_box)
{
    TrackFlashPrimitive(verts, n_verts, is_textured, box);
    const auto base = static_cast<std::uint16_t>(ActiveGpu().vertex_count);
    for (std::size_t i = 0; i < n_verts; ++i)
    {
        ActiveGpu().vertices[ActiveGpu().vertex_count + i] = verts[i];
    }
    for (std::size_t i = 0; i < n_idx; ++i)
    {
        ActiveGpu().indices[ActiveGpu().index_count + i] =
            static_cast<std::uint16_t>(base + idx[i]);
    }
    ActiveGpu().vertex_count += n_verts;
    ActiveGpu().index_count += n_idx;
    ActiveGpu().batch_has_texture = ActiveGpu().batch_has_texture || is_textured;
    ActiveGpu().batch_has_semitrans = ActiveGpu().batch_has_semitrans || is_semi;
    ActiveGpu().pending_box = UnionRect(ActiveGpu().pending_box, box);
    ActiveGpu().wide_pending_box = UnionRect(ActiveGpu().wide_pending_box, wide_box);
}

void EmitWideWingQuad(int x0, int x1, int y0, int y1, const GpuVertex& top_ref,
                      const GpuVertex& bot_ref, bool is_semi)
{
    if (x1 <= x0 || y1 <= y0)
    {
        return;
    }
    std::array<GpuVertex, kQuadVertices> wing = {top_ref, top_ref, bot_ref, bot_ref};
    constexpr std::size_t kV3 = 3U;
    wing[0].x = static_cast<std::int16_t>(x0);
    wing[0].y = static_cast<std::int16_t>(y0);
    wing[1].x = static_cast<std::int16_t>(x1);
    wing[1].y = static_cast<std::int16_t>(y0);
    wing[2].x = static_cast<std::int16_t>(x0);
    wing[2].y = static_cast<std::int16_t>(y1);
    wing[kV3].x = static_cast<std::int16_t>(x1);
    wing[kV3].y = static_cast<std::int16_t>(y1);
    const SDL_Rect wide_box = WideVerticesBounds(wing.data(), wing.size());
    FlushForHazard(false, is_semi, ActiveGpu().cur_tpage, 0, {0, 0, 0, 0}, wide_box, kQuadVertices,
                   kQuadIndices);
    constexpr std::array<std::uint16_t, kQuadIndices> kIdx = {0, 1, 2, 1, 3, 2};
    AppendVertices(wing.data(), wing.size(), kIdx.data(), kIdx.size(), false, is_semi, {0, 0, 0, 0},
                   wide_box);
}

void ComputeQuadExtents(const GpuVertex* verts, int& min_x, int& max_x, int& min_y, int& max_y)
{
    min_x = max_x = verts[0].x;
    min_y = max_y = verts[0].y;
    for (std::size_t i = 1; i < kQuadVertices; ++i)
    {
        min_x = std::min<int>(min_x, verts[i].x);
        max_x = std::max<int>(max_x, verts[i].x);
        min_y = std::min<int>(min_y, verts[i].y);
        max_y = std::max<int>(max_y, verts[i].y);
    }
}

bool FindAlignedFullscreenCorners(const GpuVertex* verts, int& min_x, int& max_x, int& min_y,
                                  int& max_y, std::array<const GpuVertex*, kQuadVertices>& corners)
{
    constexpr int kWideMinCoverW = 319;
    constexpr int kWideMinCoverH = 239;
    ComputeQuadExtents(verts, min_x, max_x, min_y, max_y);
    if (min_x > 0 || max_x < kWideMinCoverW || min_y > 0 || max_y < kWideMinCoverH)
    {
        return false;
    }
    corners.fill(nullptr);
    for (std::size_t i = 0; i < kQuadVertices; ++i)
    {
        const bool is_left = verts[i].x == min_x;
        const bool is_right = verts[i].x == max_x;
        const bool is_top = verts[i].y == min_y;
        const bool is_bot = verts[i].y == max_y;
        if ((!is_left && !is_right) || (!is_top && !is_bot))
        {
            return false;
        }
        corners[(is_right ? 1U : 0U) | (is_bot ? 2U : 0U)] = &verts[i];
    }
    return std::ranges::all_of(corners, [](const GpuVertex* p) { return p != nullptr; });
}

void MaybeAppendWideFadeWings(const GpuVertex* verts, std::size_t n_verts, bool is_textured,
                              bool is_semi)
{
    const int extra = psx::WidescreenHostExtraCols();
    if (extra <= 0 || is_textured || n_verts != kQuadVertices || ActiveGpu().draw_offset_x != 0 ||
        !IsFullWidthMainDisplayScissor(ActiveGpu().scissor))
    {
        return;
    }
    int min_x = 0;
    int max_x = 0;
    int min_y = 0;
    int max_y = 0;
    std::array<const GpuVertex*, kQuadVertices> corners{};
    if (!FindAlignedFullscreenCorners(verts, min_x, max_x, min_y, max_y, corners))
    {
        return;
    }
    constexpr std::size_t kCornerBR = 3U;
    EmitWideWingQuad(-extra, min_x, min_y, max_y, *corners[0], *corners[2], is_semi);
    const int right_x0 = std::max(max_x, kWideBaseWidth);
    EmitWideWingQuad(right_x0, kWideBaseWidth + extra, min_y, max_y, *corners[1],
                     *corners[kCornerBR], is_semi);
}

void SetVertexColor(GpuVertex& v, std::uint32_t word, bool shade_tex, bool is_semi)
{
    constexpr unsigned kShiftG = 8U;
    constexpr unsigned kShiftB = 16U;
    if (shade_tex)
    {
        v.r = static_cast<std::uint8_t>(word);
        v.g = static_cast<std::uint8_t>(word >> kShiftG);
        v.b = static_cast<std::uint8_t>(word >> kShiftB);
    }
    else
    {
        v.r = v.g = v.b = kNeutralTint;
    }
    v.a = is_semi ? kSemiAlpha : kOpaqueAlpha;
}

struct PolygonFlags
{
    bool textured = false;
    bool gouraud = false;
    bool semi = false;
    bool quad = false;
    bool shade = false;
};

void DecodeVertexUv(GpuVertex& v, std::uint32_t uv, std::size_t index, std::uint16_t& clut,
                    std::uint16_t& tpage)
{
    v.u = static_cast<std::int16_t>(uv & kByteMask);
    v.v = static_cast<std::int16_t>((uv >> kByteShift) & kByteMask);
    if (index == 0)
    {
        clut = static_cast<std::uint16_t>(uv >> kHalfWordShift);
    }
    else if (index == 1)
    {
        tpage = static_cast<std::uint16_t>(uv >> kHalfWordShift);
    }
}

int ParsePolygonVertices(const GpuPacketWord* packets, int max_len, const PolygonFlags& flags,
                         std::size_t n_verts, std::array<GpuVertex, kQuadVertices>& verts,
                         std::uint16_t& clut, std::uint16_t& tpage)
{
    auto color_word = static_cast<std::uint32_t>(packets[0]);
    int at = 1;
    for (std::size_t i = 0; i < n_verts && at < max_len; ++i)
    {
        SetVertexColor(verts[i], color_word, flags.shade, flags.semi);
        const auto xy = static_cast<std::uint32_t>(packets[at++]);
        verts[i].x = static_cast<std::int16_t>(core::SignExtend<kCoordBits>(xy));
        verts[i].y = static_cast<std::int16_t>(core::SignExtend<kCoordBits>(xy >> kHalfWordShift));
        if (flags.textured && at < max_len)
        {
            DecodeVertexUv(verts[i], static_cast<std::uint32_t>(packets[at++]), i, clut, tpage);
        }
        if (flags.gouraud && i + 1 < n_verts && at < max_len)
        {
            color_word = static_cast<std::uint32_t>(packets[at++]);
        }
    }
    return at;
}

void UnwrapAxisUv(std::array<GpuVertex, kQuadVertices>& verts, std::size_t n_verts,
                  std::int16_t GpuVertex::* uv_member, std::int16_t GpuVertex::* pos_member,
                  std::int16_t& uv_min, std::int16_t& uv_max)
{
    constexpr std::int16_t kUvWrapPeriod = 256;
    constexpr std::int16_t kUvWrapHalf = 128;
    if (uv_max - uv_min <= kUvWrapHalf)
    {
        return;
    }
    std::int16_t pos_min = verts[0].*pos_member;
    std::int16_t pos_max = verts[0].*pos_member;
    std::int16_t wrap_min = kUvWrapPeriod * 2;
    std::int16_t wrap_max = 0;
    for (std::size_t i = 0; i < n_verts; ++i)
    {
        pos_min = std::min(pos_min, verts[i].*pos_member);
        pos_max = std::max(pos_max, verts[i].*pos_member);
        const std::int16_t raw = verts[i].*uv_member;
        const auto unwrapped =
            static_cast<std::int16_t>(raw < kUvWrapHalf ? raw + kUvWrapPeriod : raw);
        wrap_min = std::min(wrap_min, unwrapped);
        wrap_max = std::max(wrap_max, unwrapped);
    }
    const int raw_span = uv_max - uv_min;
    const int wrap_span = wrap_max - wrap_min;
    const int pos_span = pos_max - pos_min;
    if (wrap_span == 1 && pos_span > 2)
    {
        return;
    }
    const bool accept_wrap =
        wrap_span < raw_span && (wrap_span <= kUvWrapHalf ||
                                 std::abs(wrap_span - pos_span) < std::abs(raw_span - pos_span));
    if (!accept_wrap)
    {
        return;
    }
    for (std::size_t i = 0; i < n_verts; ++i)
    {
        if (verts[i].*uv_member < kUvWrapHalf)
        {
            verts[i].*uv_member = static_cast<std::int16_t>(verts[i].*uv_member + kUvWrapPeriod);
        }
    }
    uv_min = wrap_min;
    uv_max = wrap_max;
}

std::uint16_t PackPolygonTpage(const PolygonFlags& flags, std::uint16_t tpage) noexcept
{
    auto packed = static_cast<std::uint16_t>(
        flags.textured
            ? ((tpage & kTpageMask) | kTpagePolygonBit)
            : ((ActiveGpu().cur_tpage & kTpageMask) | kTpageNoTextureBit | kTpagePolygonBit));
    if (flags.shade && (flags.gouraud || flags.textured))
    {
        packed = static_cast<std::uint16_t>(packed | kTpageCanDitherBit);
        if (ActiveGpu().dither_flag)
        {
            packed = static_cast<std::uint16_t>(packed | kTpageDitherBit);
        }
    }
    return packed;
}

void FinalizePolygonAttributes(std::array<GpuVertex, kQuadVertices>& verts, std::size_t n_verts,
                               const PolygonFlags& flags, std::uint16_t clut, std::uint16_t tpage)
{
    std::int16_t u_min = verts[0].u;
    std::int16_t u_max = verts[0].u;
    std::int16_t v_min = verts[0].v;
    std::int16_t v_max = verts[0].v;
    for (std::size_t i = 1; i < n_verts; ++i)
    {
        u_min = std::min(u_min, verts[i].u);
        u_max = std::max(u_max, verts[i].u);
        v_min = std::min(v_min, verts[i].v);
        v_max = std::max(v_max, verts[i].v);
    }
    if (flags.textured)
    {
        if ((ActiveGpu().cur_twin & kByteMask) == kByteMask)
        {
            UnwrapAxisUv(verts, n_verts, &GpuVertex::u, &GpuVertex::x, u_min, u_max);
        }
        if (((ActiveGpu().cur_twin >> kByteShift) & kByteMask) == kByteMask)
        {
            UnwrapAxisUv(verts, n_verts, &GpuVertex::v, &GpuVertex::y, v_min, v_max);
        }
    }
    const std::uint16_t packed_tpage = PackPolygonTpage(flags, tpage);
    for (std::size_t i = 0; i < n_verts; ++i)
    {
        verts[i].clut = clut;
        verts[i].tpage = packed_tpage;
        verts[i].twin = ActiveGpu().cur_twin;
        verts[i].u_min = u_min;
        verts[i].v_min = v_min;
        verts[i].u_max = u_max;
        verts[i].v_max = v_max;
    }
}

bool ValidTriangleSpan(const GpuVertex& a, const GpuVertex& b, const GpuVertex& c)
{
    const int dx = std::max({a.x, b.x, c.x}) - std::min({a.x, b.x, c.x});
    const int dy = std::max({a.y, b.y, c.y}) - std::min({a.y, b.y, c.y});
    return dx < kVramWidth && dy < kVramHeight;
}

int PushPolygon(const GpuPacketWord* packets, int max_len, std::uint8_t code)
{
    const PolygonFlags flags{
        .textured = (code & kPrimTextured) != 0,
        .gouraud = (code & kPrimGouraud) != 0,
        .semi = (code & kPrimSemiTrans) != 0,
        .quad = (code & kPrimExtraVertex) != 0,
        .shade = (code & 1U) == 0 || (code & kPrimTextured) == 0,
    };
    const std::size_t n_verts = flags.quad ? kQuadVertices : kTriVertices;
    std::array<GpuVertex, kQuadVertices> verts{};
    std::uint16_t clut = 0;
    std::uint16_t tpage = ActiveGpu().cur_tpage;
    const int at = ParsePolygonVertices(packets, max_len, flags, n_verts, verts, clut, tpage);
    FinalizePolygonAttributes(verts, n_verts, flags, clut, tpage);

    std::array<std::uint16_t, kQuadIndices> indices{};
    std::size_t n_idx = 0;
    if (ValidTriangleSpan(verts[0], verts[1], verts[2]))
    {
        indices[n_idx++] = 0;
        indices[n_idx++] = 1;
        indices[n_idx++] = 2;
    }
    constexpr std::size_t kQuadV3 = 3U;
    constexpr std::uint16_t kQuadI3 = 3U;
    if (flags.quad && ValidTriangleSpan(verts[1], verts[kQuadV3], verts[2]))
    {
        indices[n_idx++] = 1;
        indices[n_idx++] = kQuadI3;
        indices[n_idx++] = 2;
    }
    if (n_idx == 0U)
    {
        return at;
    }
    const SDL_Rect box = VerticesBounds(verts.data(), n_verts);
    const SDL_Rect wide_box = WideVerticesBounds(verts.data(), n_verts);
    FlushForHazard(flags.textured, flags.semi, tpage, clut, box, wide_box, n_verts, n_idx);
    AppendVertices(verts.data(), n_verts, indices.data(), n_idx, flags.textured, flags.semi, box,
                   wide_box);
    MaybeAppendWideFadeWings(verts.data(), n_verts, flags.textured, flags.semi);
    return at;
}

void EmitLineQuad(int x0, int y0, int x1, int y1, std::uint32_t color, std::uint16_t lt,
                  bool is_semi)
{
    std::array<GpuVertex, kQuadVertices> q{};
    constexpr std::size_t kV3 = 3U;
    q[0].x = static_cast<std::int16_t>(x0);
    q[0].y = static_cast<std::int16_t>(y0);
    q[1].x = static_cast<std::int16_t>(x1);
    q[1].y = static_cast<std::int16_t>(y0);
    q[2].x = static_cast<std::int16_t>(x1);
    q[2].y = static_cast<std::int16_t>(y1);
    q[kV3].x = static_cast<std::int16_t>(x0);
    q[kV3].y = static_cast<std::int16_t>(y1);
    for (GpuVertex& v : q)
    {
        SetVertexColor(v, color, true, is_semi);
        v.tpage = lt;
        v.twin = ActiveGpu().cur_twin;
    }
    const SDL_Rect box = VerticesBounds(q.data(), q.size());
    const SDL_Rect wide_box = WideVerticesBounds(q.data(), q.size());
    if ((box.w <= 0 || box.h <= 0) && (wide_box.w <= 0 || wide_box.h <= 0))
    {
        return;
    }
    if (ActiveGpu().vertex_count + kQuadVertices > kMaxVertices ||
        ActiveGpu().index_count + kQuadIndices > kMaxIndices)
    {
        Draw_FlushBuffer();
    }
    constexpr std::array<std::uint16_t, kQuadIndices> kIdx = {0, 1, 2, 0, 2, 3};
    AppendVertices(q.data(), q.size(), kIdx.data(), kIdx.size(), false, is_semi, box, wide_box);
}

std::uint32_t LerpLineColor(std::uint32_t c0, std::uint32_t c1, int step, int steps)
{
    constexpr unsigned kShiftG = 8U;
    constexpr unsigned kShiftB = 16U;
    constexpr unsigned kDdaShift = 32U;
    constexpr std::int64_t kDdaOne = std::int64_t{1} << kDdaShift;
    constexpr std::int64_t kDdaHalf = kDdaOne / 2;
    const auto interp = [step, steps](std::uint32_t a, std::uint32_t b) -> std::uint32_t
    {
        const auto da = static_cast<std::int64_t>(b) - static_cast<std::int64_t>(a);
        const std::int64_t inc = (da * kDdaOne) / steps;
        const std::int64_t val = (static_cast<std::int64_t>(a) * kDdaOne) + kDdaHalf + (inc * step);
        return static_cast<std::uint32_t>(
            core::Clamp<std::int64_t>(val >> kDdaShift, 0, kChannel8Max));
    };
    const std::uint32_t r = interp(c0 & kByteMask, c1 & kByteMask);
    const std::uint32_t g = interp((c0 >> kShiftG) & kByteMask, (c1 >> kShiftG) & kByteMask);
    const std::uint32_t b = interp((c0 >> kShiftB) & kByteMask, (c1 >> kShiftB) & kByteMask);
    return r | (g << kShiftG) | (b << kShiftB);
}

void EmitFlatLineDda(int x0, int y0, int dx, int dy, int steps, std::uint32_t color,
                     std::uint16_t lt, bool is_semi)
{
    constexpr unsigned kDdaShift = 32U;
    constexpr std::int64_t kDdaOne = std::int64_t{1} << kDdaShift;
    constexpr std::int64_t kDdaHalf = kDdaOne / 2;
    const bool horiz = std::abs(dx) >= std::abs(dy);
    const std::int64_t step_x = (static_cast<std::int64_t>(dx) * kDdaOne) / steps;
    const std::int64_t step_y = (static_cast<std::int64_t>(dy) * kDdaOne) / steps;
    std::int64_t cx = (static_cast<std::int64_t>(x0) * kDdaOne) + kDdaHalf - (dx < 0 ? 1 : 0);
    std::int64_t cy = (static_cast<std::int64_t>(y0) * kDdaOne) + kDdaHalf - (dy < 0 ? 1 : 0);

    int run_x0 = static_cast<int>(cx >> kDdaShift);
    int run_y0 = static_cast<int>(cy >> kDdaShift);
    int run_x1 = run_x0;
    int run_y1 = run_y0;
    for (int i = 1; i <= steps; ++i)
    {
        cx += step_x;
        cy += step_y;
        const int px = static_cast<int>(cx >> kDdaShift);
        const int py = static_cast<int>(cy >> kDdaShift);
        if (horiz ? (py == run_y0) : (px == run_x0))
        {
            run_x1 = px;
            run_y1 = py;
            continue;
        }
        EmitLineQuad(std::min(run_x0, run_x1), std::min(run_y0, run_y1),
                     std::max(run_x0, run_x1) + 1, std::max(run_y0, run_y1) + 1, color, lt,
                     is_semi);
        run_x0 = run_x1 = px;
        run_y0 = run_y1 = py;
    }
    EmitLineQuad(std::min(run_x0, run_x1), std::min(run_y0, run_y1), std::max(run_x0, run_x1) + 1,
                 std::max(run_y0, run_y1) + 1, color, lt, is_semi);
}

void EmitGouraudLineDda(int x0, int y0, int dx, int dy, int steps, std::uint32_t c0,
                        std::uint32_t c1, std::uint16_t lt, bool is_semi)
{
    constexpr unsigned kDdaShift = 32U;
    constexpr std::int64_t kDdaOne = std::int64_t{1} << kDdaShift;
    constexpr std::int64_t kDdaHalf = kDdaOne / 2;
    const std::int64_t step_x = (static_cast<std::int64_t>(dx) * kDdaOne) / steps;
    const std::int64_t step_y = (static_cast<std::int64_t>(dy) * kDdaOne) / steps;
    std::int64_t cx = (static_cast<std::int64_t>(x0) * kDdaOne) + kDdaHalf - (dx < 0 ? 1 : 0);
    std::int64_t cy = (static_cast<std::int64_t>(y0) * kDdaOne) + kDdaHalf - (dy < 0 ? 1 : 0);
    for (int i = 0; i <= steps; ++i)
    {
        const int px = static_cast<int>(cx >> kDdaShift);
        const int py = static_cast<int>(cy >> kDdaShift);
        EmitLineQuad(px, py, px + 1, py + 1, LerpLineColor(c0, c1, i, steps), lt, is_semi);
        cx += step_x;
        cy += step_y;
    }
}

SDL_Rect ClipLineBoxToWide(const SDL_Rect& raw) noexcept
{
    const int extra = psx::WidescreenHostExtraCols();
    if (extra <= 0 || !IsMainDisplayScissor(ActiveGpu().scissor))
    {
        return {0, 0, 0, 0};
    }
    const SDL_Rect raw_wide{raw.x + extra, raw.y, raw.w, raw.h};
    const SDL_Rect wide_sc = WideScissorRect(ActiveGpu().scissor, extra);
    SDL_Rect clipped{};
    return SDL_GetRectIntersection(&raw_wide, &wide_sc, &clipped) ? clipped : SDL_Rect{0, 0, 0, 0};
}

void EmitLineSegment(std::int16_t x0, std::int16_t y0, std::int16_t x1, std::int16_t y1,
                     std::uint32_t c0, std::uint32_t c1, bool is_semi)
{
    const int dx = static_cast<int>(x1) - static_cast<int>(x0);
    const int dy = static_cast<int>(y1) - static_cast<int>(y0);
    if (std::abs(dx) >= kVramWidth || std::abs(dy) >= kVramHeight)
    {
        return;
    }
    const int min_x = std::min(static_cast<int>(x0), static_cast<int>(x1));
    const int min_y = std::min(static_cast<int>(y0), static_cast<int>(y1));
    const int max_x = std::max(static_cast<int>(x0), static_cast<int>(x1));
    const int max_y = std::max(static_cast<int>(y0), static_cast<int>(y1));
    const SDL_Rect raw{min_x + ActiveGpu().draw_offset_x, min_y + ActiveGpu().draw_offset_y,
                       max_x - min_x + 1, max_y - min_y + 1};
    const SDL_Rect line_clip = ActiveLineClipRect();
    SDL_Rect seg_clip{};
    if (!SDL_GetRectIntersection(&raw, &line_clip, &seg_clip))
    {
        return;
    }
    SDL_Rect seg_box{0, 0, 0, 0};
    (void)SDL_GetRectIntersection(&raw, &ActiveGpu().scissor, &seg_box);
    FlushForHazard(false, is_semi, ActiveGpu().cur_tpage, 0, seg_box, ClipLineBoxToWide(raw),
                   kQuadVertices, kQuadIndices);

    auto lt = static_cast<std::uint16_t>((ActiveGpu().cur_tpage & kTpageMask) | kTpageNoTextureBit |
                                         kTpageCanDitherBit);
    if (ActiveGpu().dither_flag)
    {
        lt = static_cast<std::uint16_t>(lt | kTpageDitherBit);
    }
    const int steps = std::max(std::abs(dx), std::abs(dy));
    if (steps == 0)
    {
        EmitLineQuad(x0, y0, x0 + 1, y0 + 1, c0, lt, is_semi);
        return;
    }
    constexpr std::uint32_t kRgbMask = 0x00FFFFFFU;
    if ((c0 & kRgbMask) == (c1 & kRgbMask))
    {
        EmitFlatLineDda(x0, y0, dx, dy, steps, c0, lt, is_semi);
        return;
    }
    EmitGouraudLineDda(x0, y0, dx, dy, steps, c0, c1, lt, is_semi);
}

int PushLine(const GpuPacketWord* packets, int max_len, std::uint8_t code)
{
    const bool is_gouraud = (code & kPrimGouraud) != 0;
    const bool is_semi = (code & kPrimSemiTrans) != 0;
    int points = static_cast<int>((static_cast<unsigned>(code) >> 2U) & kTwoBitMask) + 1;
    const bool has_pad = points != 1;
    if (points == 1)
    {
        points = 2;
    }
    std::array<std::int16_t, kQuadVertices> px{};
    std::array<std::int16_t, kQuadVertices> py{};
    std::array<std::uint32_t, kQuadVertices> colors{};
    colors.fill(static_cast<std::uint32_t>(packets[0]));
    int at = 1;
    int parsed = 0;
    for (int i = 0; i < points && at < max_len; ++i)
    {
        const auto idx = static_cast<std::size_t>(i);
        const auto xy = static_cast<std::uint32_t>(packets[at++]);
        px[idx] = static_cast<std::int16_t>(core::SignExtend<kCoordBits>(xy));
        py[idx] = static_cast<std::int16_t>(core::SignExtend<kCoordBits>(xy >> kHalfWordShift));
        parsed = i + 1;
        if (is_gouraud && i + 1 < points && at < max_len)
        {
            colors[idx + 1U] = static_cast<std::uint32_t>(packets[at++]);
        }
    }
    if (has_pad && at < max_len)
    {
        ++at;
    }
    for (int s = 0; s + 1 < parsed; ++s)
    {
        const auto idx = static_cast<std::size_t>(s);
        EmitLineSegment(px[idx], py[idx], px[idx + 1], py[idx + 1], colors[idx], colors[idx + 1],
                        is_semi);
    }
    return at;
}

int DecodeTileSize(std::uint8_t code, const GpuPacketWord* packets, int& at, int max_len, int& w,
                   int& h)
{
    constexpr std::uint8_t kTileVar = 0x60U;
    constexpr std::uint8_t kSprtVar = 0x64U;
    constexpr std::uint8_t kTile1 = 0x68U;
    constexpr std::uint8_t kSprt1 = 0x6CU;
    constexpr std::uint8_t kTile8 = 0x70U;
    constexpr std::uint8_t kSprt8 = 0x74U;
    constexpr int kSize8 = 8;
    constexpr int kSize16 = 16;

    switch (static_cast<unsigned>(code) & ~kTwoBitMask)
    {
    case kTileVar:
    case kSprtVar:
    {
        if (at >= max_len)
        {
            w = 0;
            h = 0;
            return 0;
        }
        const auto wh = static_cast<std::uint32_t>(packets[at++]);
        w = static_cast<int>(wh & kTileWidthMask);
        h = static_cast<int>((wh >> kHalfWordShift) & kTileHeightMask);
        return 0;
    }
    case kTile1:
    case kSprt1:
        w = h = 1;
        return 0;
    case kTile8:
    case kSprt8:
        w = h = kSize8;
        return 0;
    default:
        w = h = kSize16;
        return 0;
    }
}

struct TileSpec
{
    int x = 0;
    int y = 0;
    int w = 0;
    int h = 0;
    int tu = 0;
    int tv = 0;
    std::uint16_t clut = 0;
    std::uint32_t color_word = 0;
    bool textured = false;
    bool semi = false;
    bool shade = false;
};

void EmitTileQuad(const TileSpec& tile)
{
    const int u0 = ActiveGpu().tex_flip_x ? (tile.tu + 1) : tile.tu;
    const int u1 = ActiveGpu().tex_flip_x ? (tile.tu + 1 - tile.w) : (tile.tu + tile.w);
    const int v0 = ActiveGpu().tex_flip_y ? (tile.tv + 1) : tile.tv;
    const int v1 = ActiveGpu().tex_flip_y ? (tile.tv + 1 - tile.h) : (tile.tv + tile.h);
    const auto u_min =
        static_cast<std::int16_t>(ActiveGpu().tex_flip_x ? (tile.tu - tile.w + 1) : tile.tu);
    const auto u_max =
        static_cast<std::int16_t>(ActiveGpu().tex_flip_x ? tile.tu : (tile.tu + tile.w - 1));
    const auto v_min =
        static_cast<std::int16_t>(ActiveGpu().tex_flip_y ? (tile.tv - tile.h + 1) : tile.tv);
    const auto v_max =
        static_cast<std::int16_t>(ActiveGpu().tex_flip_y ? tile.tv : (tile.tv + tile.h - 1));

    const std::uint16_t tpage =
        tile.textured
            ? static_cast<std::uint16_t>(ActiveGpu().cur_tpage & kTpageMask)
            : static_cast<std::uint16_t>((ActiveGpu().cur_tpage & kTpageMask) | kTpageNoTextureBit);

    std::array<GpuVertex, kQuadVertices> q{};
    const std::array<int, kQuadVertices> vx = {tile.x, tile.x + tile.w, tile.x, tile.x + tile.w};
    const std::array<int, kQuadVertices> vy = {tile.y, tile.y, tile.y + tile.h, tile.y + tile.h};
    const std::array<int, kQuadVertices> vu = {u0, u1, u0, u1};
    const std::array<int, kQuadVertices> vv = {v0, v0, v1, v1};
    for (std::size_t i = 0; i < q.size(); ++i)
    {
        q[i].x = static_cast<std::int16_t>(vx[i]);
        q[i].y = static_cast<std::int16_t>(vy[i]);
        q[i].u = static_cast<std::int16_t>(vu[i]);
        q[i].v = static_cast<std::int16_t>(vv[i]);
        q[i].clut = tile.clut;
        q[i].tpage = tpage;
        q[i].twin = ActiveGpu().cur_twin;
        q[i].u_min = u_min;
        q[i].v_min = v_min;
        q[i].u_max = u_max;
        q[i].v_max = v_max;
        SetVertexColor(q[i], tile.color_word, tile.shade, tile.semi);
    }

    const SDL_Rect box = VerticesBounds(q.data(), q.size());
    const SDL_Rect wide_box = WideVerticesBounds(q.data(), q.size());
    FlushForHazard(tile.textured, tile.semi, ActiveGpu().cur_tpage, tile.clut, box, wide_box,
                   kQuadVertices, kQuadIndices);
    constexpr std::array<std::uint16_t, kQuadIndices> kIdx = {0, 1, 2, 1, 3, 2};
    AppendVertices(q.data(), q.size(), kIdx.data(), kIdx.size(), tile.textured, tile.semi, box,
                   wide_box);
    MaybeAppendWideFadeWings(q.data(), q.size(), tile.textured, tile.semi);
}

int PushTile(const GpuPacketWord* packets, int max_len, std::uint8_t code)
{
    TileSpec tile{};
    tile.textured = (code & kPrimTextured) != 0;
    tile.semi = (code & kPrimSemiTrans) != 0;
    tile.shade = (code & 1U) == 0 || !tile.textured;
    tile.color_word = static_cast<std::uint32_t>(packets[0]);
    int at = 1;
    if (at >= max_len)
    {
        return at;
    }
    const auto xy = static_cast<std::uint32_t>(packets[at++]);
    tile.x = static_cast<std::int16_t>(core::SignExtend<kCoordBits>(xy));
    tile.y = static_cast<std::int16_t>(core::SignExtend<kCoordBits>(xy >> kHalfWordShift));
    if (tile.textured && at < max_len)
    {
        const auto uv = static_cast<std::uint32_t>(packets[at++]);
        tile.tu = static_cast<int>(uv & kByteMask);
        tile.tv = static_cast<int>((uv >> kByteShift) & kByteMask);
        tile.clut = static_cast<std::uint16_t>(uv >> kHalfWordShift);
    }
    if (at <= max_len)
    {
        DecodeTileSize(code, packets, at, max_len, tile.w, tile.h);
    }
    if (tile.w > 0 && tile.h > 0)
    {
        EmitTileQuad(tile);
    }
    return at;
}

void UpdateScissor()
{
    const int width = ActiveGpu().area_end_x - ActiveGpu().area_start_x + 1;
    const int height = ActiveGpu().area_end_y - ActiveGpu().area_start_y + 1;
    const SDL_Rect next =
        (width <= 0 || height <= 0)
            ? SDL_Rect{0, 0, 0, 0}
            : ClampToVram({ActiveGpu().area_start_x, ActiveGpu().area_start_y, width, height});
    if (next.x == ActiveGpu().scissor.x && next.y == ActiveGpu().scissor.y &&
        next.w == ActiveGpu().scissor.w && next.h == ActiveGpu().scissor.h)
    {
        return;
    }
    if (!ActiveGpu().device && !InitPlatform())
    {
        return;
    }
    Draw_FlushBuffer();
    ActiveGpu().scissor = next;
}

bool UploadBatchGeometry(SDL_GPUCommandBuffer* cmd, bool needs_dst, bool draw_wide)
{
    SDL_GPUDevice* dev = ActiveGpu().device.get();
    auto* mapped = static_cast<std::uint8_t*>(
        SDL_MapGPUTransferBuffer(dev, ActiveGpu().vtx_transfer.Get(), true));
    if (mapped == nullptr)
    {
        return false;
    }
    const auto vtx_bytes = static_cast<Uint32>(ActiveGpu().vertex_count * sizeof(GpuVertex));
    const auto idx_bytes = static_cast<Uint32>(ActiveGpu().index_count * sizeof(std::uint16_t));
    const auto idx_off = static_cast<Uint32>(kMaxVertices * sizeof(GpuVertex));
    std::memcpy(mapped, ActiveGpu().vertices.data(), vtx_bytes);
    std::memcpy(mapped + idx_off, ActiveGpu().indices.data(), idx_bytes);
    SDL_UnmapGPUTransferBuffer(dev, ActiveGpu().vtx_transfer.Get());

    SDL_Rect copy_1x =
        ActiveGpu().batch_has_texture ? ActiveGpu().vram_dirty : SDL_Rect{0, 0, 0, 0};
    const SDL_Rect dst_box = ClampToVram(ActiveGpu().pending_box);
    if (needs_dst)
    {
        copy_1x = UnionRect(copy_1x, dst_box);
    }

    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    const SDL_GPUTransferBufferLocation vsrc{ActiveGpu().vtx_transfer.Get(), 0};
    const SDL_GPUBufferRegion vdst{ActiveGpu().vbuf.Get(), 0, vtx_bytes};
    SDL_UploadToGPUBuffer(copy, &vsrc, &vdst, true);
    const SDL_GPUTransferBufferLocation isrc{ActiveGpu().vtx_transfer.Get(), idx_off};
    const SDL_GPUBufferRegion idst{ActiveGpu().ibuf.Get(), 0, idx_bytes};
    SDL_UploadToGPUBuffer(copy, &isrc, &idst, true);
    CopyTextureRegion(copy, ActiveGpu().vram_1x.Get(), ActiveGpu().vram_sample.Get(), copy_1x);
    if (copy_1x.w > 0 && copy_1x.h > 0 && ActiveGpu().batch_has_texture)
    {
        ActiveGpu().vram_dirty = {0, 0, 0, 0};
    }
    if (needs_dst && HasDisplayTarget() && EnsureDstNx())
    {
        CopyTextureRegion(copy, ActiveGpu().display_nx.Get(), ActiveGpu().dst_nx.Get(),
                          ScaleRect(dst_box, ActiveRenderScale()));
    }
    if (needs_dst && draw_wide && EnsureWideDst())
    {
        const SDL_Rect wide_dst_box = ClampToWide(ActiveGpu().wide_pending_box);
        CopyTextureRegion(copy, ActiveGpu().wide_target.Get(), ActiveGpu().wide_dst.Get(),
                          ScaleRect(wide_dst_box, ActiveGpu().wide_target_scale));
    }
    SDL_EndGPUCopyPass(copy);
    return true;
}

bool HasEmptyScissor()
{
    return ActiveGpu().scissor.w <= 0 || ActiveGpu().scissor.h <= 0;
}

}
}

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    using namespace frontend::gpu_detail;

    void Draw_Reset(void)
    {
        Draw_FlushBuffer();
        ActiveGpu().cur_tpage = 0;
        ActiveGpu().cur_twin = kDefaultTwin;
        ActiveGpu().tex_flip_x = false;
        ActiveGpu().tex_flip_y = false;
        ActiveGpu().dither_flag = false;
        ActiveGpu().set_mask = false;
        ActiveGpu().check_mask = false;
    }

    void Draw_DisplayEnable(unsigned int on)
    {
        ActiveGpu().disp_on = on != 0;
        if (ActiveGpu().disp_on)
        {
            ApplyDisplayPendingChanges();
        }
    }

    void Draw_DisplayArea(unsigned int x, unsigned int y)
    {
        if (std::cmp_not_equal(ActiveGpu().disp_x, x) || std::cmp_not_equal(ActiveGpu().disp_y, y))
        {
            ActiveGpu().disp_x = static_cast<int>(x);
            ActiveGpu().disp_y = static_cast<int>(y);
            ActiveGpu().rgb24_dirty = true;
            ApplyDisplayPendingChanges();
        }
    }

    void Draw_DisplayHorizontalRange(unsigned int start, unsigned int end)
    {
        ActiveGpu().disp_horiz = static_cast<int>(end - start) / kHorizRangeDivisor;
        ApplyDisplayPendingChanges();
    }

    void Draw_DisplayVerticalRange(unsigned int start, unsigned int end)
    {
        if (end > start)
        {
            ActiveGpu().disp_v_lines = static_cast<int>(end - start);
        }
    }

    void Draw_SetDisplayMode(const psx::VideoDisplayMode* mode)
    {
        const bool prev_rgb24 = ActiveGpu().display_rgb24;
        const int prev_w = ActiveGpu().disp_w;
        const int prev_h = ActiveGpu().disp_h;
        ActiveGpu().display_rgb24 = mode->rgb24 != 0;
        ActiveGpu().display_pal = mode->pal != 0;
        constexpr std::array<int, 4> kWidths = {
            static_cast<int>(kDefaultDisplayWidth),
            static_cast<int>(kWidth320),
            static_cast<int>(kWidth512),
            static_cast<int>(kWidth640),
        };
        ActiveGpu().disp_w = mode->horizontal_resolution_384 != 0
                                 ? static_cast<int>(kWidth384)
                                 : kWidths[mode->horizontal_resolution & kTwoBitMask];
        ActiveGpu().disp_h = mode->vertical_resolution != 0
                                 ? static_cast<int>(kHeight480)
                                 : static_cast<int>(kDefaultDisplayHeight);
        if (prev_rgb24 != ActiveGpu().display_rgb24 || prev_w != ActiveGpu().disp_w ||
            prev_h != ActiveGpu().disp_h)
        {
            ActiveGpu().rgb24_dirty = true;
        }
        HandleRgb24ModeTransition(prev_rgb24);
        ApplyDisplayPendingChanges();
        const double fps = mode->pal != 0 ? kPalFps : kNtscFps;
        if (fps != ActiveGpu().target_fps)
        {
            UpdateTargetFramerate(fps);
        }
    }

    void Draw_SetTexpageMode(const psx::VideoTexpageMode* p)
    {
        constexpr unsigned kTexYShift = 4U;
        constexpr unsigned kSemiShift = 5U;
        constexpr unsigned kBppShift = 7U;
        constexpr unsigned kDitherShift = 9U;
        constexpr unsigned kDfeShift = 10U;
        constexpr unsigned kExtraVramShift = 11U;
        constexpr std::uint32_t kMask4 = 0xFU;
        constexpr std::uint32_t kMask2 = 0x3U;
        const auto mode = static_cast<std::uint16_t>(
            (p->tex_x & kMask4) | ((p->tex_y & 1U) << kTexYShift) |
            ((p->semi_transparency & kMask2) << kSemiShift) | ((p->bpp & kMask2) << kBppShift) |
            ((p->dither & 1U) << kDitherShift) | ((p->dfe & 1U) << kDfeShift) |
            ((p->tex_y_extra_vram & 1U) << kExtraVramShift));
        const bool next_dither = (mode & kTpageDitherFlag) != 0;
        if (next_dither != ActiveGpu().dither_flag)
        {
            Draw_FlushBuffer();
            ActiveGpu().dither_flag = next_dither;
        }
        ActiveGpu().cur_tpage = static_cast<std::uint16_t>(mode & kTpageMask);
        ActiveGpu().tex_flip_x = p->tex_flip_x != 0;
        ActiveGpu().tex_flip_y = p->tex_flip_y != 0;
    }

    void Draw_SetTextureWindow(unsigned int mask_x, unsigned int mask_y, unsigned int off_x,
                               unsigned int off_y)
    {
        constexpr unsigned kMask5 = 0x1FU;
        constexpr unsigned kStep = 8U;
        const auto mx = static_cast<std::uint8_t>(~((mask_x & kMask5) * kStep));
        const auto my = static_cast<std::uint8_t>(~((mask_y & kMask5) * kStep));
        const auto ox = static_cast<std::uint8_t>(((off_x & mask_x) & kMask5) * kStep);
        const auto oy = static_cast<std::uint8_t>(((off_y & mask_y) & kMask5) * kStep);
        ActiveGpu().cur_twin = static_cast<std::uint32_t>(mx) |
                               (static_cast<std::uint32_t>(my) << kByteShift) |
                               (static_cast<std::uint32_t>(ox) << kHalfWordShift) |
                               (static_cast<std::uint32_t>(oy) << kTopByteShift);
    }

    void Draw_SetAreaStart(int x, int y)
    {
        ActiveGpu().area_start_x = x;
        ActiveGpu().area_start_y = y;
        UpdateScissor();
    }

    void Draw_SetAreaEnd(int x, int y)
    {
        ActiveGpu().area_end_x = x;
        ActiveGpu().area_end_y = y;
        UpdateScissor();
    }

    void Draw_SetOffset(int x, int y)
    {
        const int next_x = core::SignExtend<kCoordBits>(static_cast<std::uint32_t>(x));
        const int next_y = core::SignExtend<kCoordBits>(static_cast<std::uint32_t>(y));
        if (next_x != ActiveGpu().draw_offset_x || next_y != ActiveGpu().draw_offset_y)
        {
            Draw_FlushBuffer();
            ActiveGpu().draw_offset_x = next_x;
            ActiveGpu().draw_offset_y = next_y;
        }
    }

    int Draw_SetHorizontalGrid(unsigned int source_width, unsigned int target_width)
    {
        if (source_width == 0 || target_width == 0)
        {
            return -1;
        }
        if (ActiveGpu().grid_src_w != source_width || ActiveGpu().grid_dst_w != target_width)
        {
            Draw_FlushBuffer();
            ActiveGpu().grid_src_w = source_width;
            ActiveGpu().grid_dst_w = target_width;
        }
        return 0;
    }

    void Draw_SetMask(int set_mask, int check_mask)
    {
        const bool next_set = set_mask != 0;
        const bool next_check = check_mask != 0;
        if (next_set != ActiveGpu().set_mask || next_check != ActiveGpu().check_mask)
        {
            Draw_FlushBuffer();
            ActiveGpu().set_mask = next_set;
            ActiveGpu().check_mask = next_check;
        }
    }

    void Draw_ResetBuffer(void)
    {
        ActiveGpu().vertex_count = 0;
        ActiveGpu().index_count = 0;
        ActiveGpu().batch_has_texture = false;
        ActiveGpu().batch_has_semitrans = false;
        ActiveGpu().pending_box = {0, 0, 0, 0};
        ActiveGpu().wide_pending_box = {0, 0, 0, 0};
    }

    int Draw_PushPrim(const GpuPacketWord* packets, int max_len)
    {
        if (packets == nullptr || max_len <= 0)
        {
            return 0;
        }
        const auto code = static_cast<std::uint8_t>((packets[0] >> kTopByteShift) & kByteMask);
        if ((code & kPrimLineFlag) == 0 && (code & kPrimTriangle) != 0)
        {
            return PushPolygon(packets, max_len, code);
        }
        if ((code & kPrimTypeMask) == kPrimLineFlag)
        {
            return PushLine(packets, max_len, code);
        }
        if ((code & kPrimTypeMask) == kPrimTileFlag)
        {
            return PushTile(packets, max_len, code);
        }
        return 1;
    }

    void DispatchFlushTargets(SDL_GPUCommandBuffer* cmd, bool needs_dst, bool draw_wide,
                              bool draw_upscaled)
    {
        const BatchTargetSpec vram_spec{
            .target = ActiveGpu().vram_1x.Get(),
            .dst_tex = ActiveGpu().vram_sample.Get(),
            .scale = 1U,
            .offset_x_extra = 0,
            .target_w = kVramWidth,
            .target_h = kVramHeight,
            .scissor_1x = ActiveGpu().scissor,
            .use_upscaled = false,
            .canonical = true,
        };
        DrawBatchToTarget(cmd, vram_spec);
        if (HasDisplayTarget() && (!needs_dst || ActiveGpu().dst_nx))
        {
            const BatchTargetSpec nx_spec{
                .target = ActiveGpu().display_nx.Get(),
                .dst_tex = needs_dst ? ActiveGpu().dst_nx.Get() : ActiveGpu().vram_sample.Get(),
                .msaa_target = ActiveGpu().msaa_target.Get(),
                .msaa_dirty = &ActiveGpu().msaa_dirty,
                .scale = ActiveRenderScale(),
                .offset_x_extra = 0,
                .target_w = kVramWidth,
                .target_h = kVramHeight,
                .scissor_1x = ActiveGpu().scissor,
                .use_upscaled = draw_upscaled,
                .canonical = false,
            };
            DrawBatchToTarget(cmd, nx_spec);
        }
        if (draw_wide && (!needs_dst || ActiveGpu().wide_dst))
        {
            const int extra = psx::WidescreenHostExtraCols();
            const BatchTargetSpec wide_spec{
                .target = ActiveGpu().wide_target.Get(),
                .dst_tex = needs_dst ? ActiveGpu().wide_dst.Get() : ActiveGpu().vram_sample.Get(),
                .msaa_target = ActiveGpu().wide_msaa_target.Get(),
                .msaa_dirty = &ActiveGpu().wide_msaa_dirty,
                .scale = ActiveGpu().wide_target_scale,
                .offset_x_extra = extra,
                .target_w = WideLogicalWidth(),
                .target_h = kWideBaseHeight,
                .scissor_1x = WideScissorRect(ActiveGpu().scissor, extra),
                .use_upscaled = draw_upscaled,
                .canonical = false,
            };
            DrawBatchToTarget(cmd, wide_spec);
        }
    }

    bool ShouldDrawUpscaledBatch(bool draw_wide) noexcept
    {
        const bool has_hi_target = (HasDisplayTarget() && ActiveRenderScale() > 1U) || draw_wide;
        return ActiveGpu().texture_scale > 1 && ActiveGpu().batch_has_texture && has_hi_target;
    }

    void Draw_FlushBuffer(void)
    {
        if (ActiveGpu().vertex_count == 0 || ActiveGpu().index_count == 0)
        {
            return;
        }
        if (HasEmptyScissor())
        {
            Draw_ResetBuffer();
            return;
        }
        BOF3_ZONE_SCOPED_N("GPU::FlushBatch");
        if (!ActiveGpu().device && !InitPlatform())
        {
            Draw_ResetBuffer();
            return;
        }
        const bool draw_wide = psx::WidescreenHostExtraCols() > 0 && !ActiveGpu().display_rgb24 &&
                               IsMainDisplayScissor(ActiveGpu().scissor) && EnsureWideTarget();
        const bool draw_upscaled = ShouldDrawUpscaledBatch(draw_wide);
        SDL_GPUCommandBuffer* cmd = AcquireCmd();
        const bool needs_dst = ActiveGpu().batch_has_semitrans || ActiveGpu().check_mask;
        if (cmd == nullptr || !UploadBatchGeometry(cmd, needs_dst, draw_wide))
        {
            return;
        }
        if (draw_upscaled)
        {
            PrepareBatchTexScaleRuns(cmd);
        }

        DispatchFlushTargets(cmd, needs_dst, draw_wide, draw_upscaled);
        ++ActiveGpu().frame_batches;
        ActiveGpu().frame_triangles +=
            static_cast<std::uint32_t>(ActiveGpu().index_count / kTriIndices);
        const SDL_Rect dirty_box = ClampToVram(ActiveGpu().pending_box);
        MarkShadowTilesInvalid(dirty_box);
        MarkVramDirty(dirty_box);
        Draw_ResetBuffer();
    }
}
// NOLINTEND(readability-identifier-naming)
