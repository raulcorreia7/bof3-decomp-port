#include "psx/backend.h"
#include "psx/psyq/libgpu.h"
#include "psx/video.h"

#include "core/log.h"
#include "core/math.h"
#include "frontend/host.h"
#include "frontend/shaders/psx_spv.h"
#include "frontend/video_sdl3.h"
#include "gpu_sdl3_internal.h"
#include "platform/platform.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <format>
#include <span>
#include <utility>
#include <vector>

namespace frontend
{
namespace gpu_detail
{

SDL_GPUShader* CreateSpvShaderRaw(SDL_GPUDevice* dev, const std::uint8_t* code, std::size_t len,
                                  SDL_GPUShaderStage stage, std::uint32_t samplers,
                                  std::uint32_t uniform_buffers)
{
    if ((SDL_GetGPUShaderFormats(dev) & SDL_GPU_SHADERFORMAT_SPIRV) == 0U)
    {
        core::Log::Error("psyz", "SDL_GPU device does not support Vulkan SPIR-V shaders");
        return nullptr;
    }
    SDL_GPUShaderCreateInfo info{};
    info.stage = stage;
    info.format = SDL_GPU_SHADERFORMAT_SPIRV;
    info.code = code;
    info.code_size = len;
    info.entrypoint = "main";
    info.num_samplers = samplers;
    info.num_uniform_buffers = uniform_buffers;
    SDL_GPUShader* shader = SDL_CreateGPUShader(dev, &info);
    if (shader == nullptr)
    {
        core::Log::Error("psyz", "SDL_CreateGPUShader: {}", SDL_GetError());
    }
    return shader;
}

namespace
{
GpuContext s_active_gpu;

struct SpvShaderDesc
{
    const std::uint8_t* spv = nullptr;
    std::size_t spv_len = 0;
    SDL_GPUShaderStage stage = SDL_GPU_SHADERSTAGE_VERTEX;
    std::uint32_t samplers = 0;
    std::uint32_t uniform_buffers = 0;
};

GpuShaderHandle CreateSpvShader(const SpvShaderDesc& desc)
{
    SDL_GPUDevice* dev = ActiveGpu().device.get();
    SDL_GPUShader* shader = CreateSpvShaderRaw(dev, desc.spv, desc.spv_len, desc.stage,
                                               desc.samplers, desc.uniform_buffers);
    return shader != nullptr ? GpuShaderHandle{dev, shader} : GpuShaderHandle{};
}

GpuPipelineHandle CreateGraphicsPipeline(SDL_GPUShader* vs, SDL_GPUShader* fs,
                                         SDL_GPUTextureFormat format, SDL_GPUPrimitiveType prim,
                                         Uint32 pitch,
                                         std::span<const SDL_GPUVertexAttribute> attribs,
                                         SDL_GPUSampleCount sample_count = SDL_GPU_SAMPLECOUNT_1)
{
    SDL_GPUDevice* dev = ActiveGpu().device.get();
    const SDL_GPUVertexBufferDescription vb_desc{.slot = 0,
                                                 .pitch = pitch,
                                                 .input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX,
                                                 .instance_step_rate = 0};
    SDL_GPUColorTargetDescription target{};
    target.format = format;
    SDL_GPUGraphicsPipelineCreateInfo info{};
    info.vertex_shader = vs;
    info.fragment_shader = fs;
    if (!attribs.empty())
    {
        info.vertex_input_state.vertex_buffer_descriptions = &vb_desc;
        info.vertex_input_state.num_vertex_buffers = 1;
        info.vertex_input_state.vertex_attributes = attribs.data();
        info.vertex_input_state.num_vertex_attributes = static_cast<Uint32>(attribs.size());
    }
    info.primitive_type = prim;
    info.multisample_state.sample_count = sample_count;
    info.target_info.color_target_descriptions = &target;
    info.target_info.num_color_targets = 1;
    info.target_info.depth_stencil_format = SDL_GPU_TEXTUREFORMAT_INVALID;
    SDL_GPUGraphicsPipeline* pipe = SDL_CreateGPUGraphicsPipeline(dev, &info);
    if (pipe == nullptr)
    {
        core::Log::Error("psyz", "SDL_CreateGPUGraphicsPipeline: {}", SDL_GetError());
        return {};
    }
    return {dev, pipe};
}

GpuPipelineHandle CreatePsxPipeline(SDL_GPUShader* vs, SDL_GPUShader* fs,
                                    SDL_GPUSampleCount sample_count = SDL_GPU_SAMPLECOUNT_1)
{
    static constexpr std::array<SDL_GPUVertexAttribute, 6> kAttribs = {{
        {0, 0, SDL_GPU_VERTEXELEMENTFORMAT_SHORT2, static_cast<Uint32>(offsetof(GpuVertex, x))},
        {1, 0, SDL_GPU_VERTEXELEMENTFORMAT_SHORT2, static_cast<Uint32>(offsetof(GpuVertex, u))},
        {2, 0, SDL_GPU_VERTEXELEMENTFORMAT_USHORT2, static_cast<Uint32>(offsetof(GpuVertex, clut))},
        {3, 0, SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4_NORM,
         static_cast<Uint32>(offsetof(GpuVertex, r))},
        {4, 0, SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4, static_cast<Uint32>(offsetof(GpuVertex, twin))},
        {5, 0, SDL_GPU_VERTEXELEMENTFORMAT_SHORT4, static_cast<Uint32>(offsetof(GpuVertex, u_min))},
    }};
    return CreateGraphicsPipeline(vs, fs, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
                                  SDL_GPU_PRIMITIVETYPE_TRIANGLELIST, sizeof(GpuVertex), kAttribs,
                                  sample_count);
}

GpuPipelineHandle CreateClearPipeline(SDL_GPUShader* vs, SDL_GPUShader* fs)
{
    static constexpr std::array<SDL_GPUVertexAttribute, 2> kAttribs = {{
        {0, 0, SDL_GPU_VERTEXELEMENTFORMAT_SHORT2, static_cast<Uint32>(offsetof(ClearVertex, x))},
        {1, 0, SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4_NORM,
         static_cast<Uint32>(offsetof(ClearVertex, r))},
    }};
    return CreateGraphicsPipeline(vs, fs, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
                                  SDL_GPU_PRIMITIVETYPE_TRIANGLESTRIP, sizeof(ClearVertex),
                                  kAttribs);
}

GpuPipelineHandle CreatePresentPipeline(SDL_GPUShader* vs, SDL_GPUShader* fs,
                                        SDL_GPUTextureFormat format,
                                        SDL_GPUSampleCount sample_count = SDL_GPU_SAMPLECOUNT_1)
{
    return CreateGraphicsPipeline(vs, fs, format, SDL_GPU_PRIMITIVETYPE_TRIANGLELIST, 0U, {},
                                  sample_count);
}

bool CreatePipelines()
{
    const GpuShaderHandle psx_vs = CreateSpvShader(
        {frontend::kPsxVertSpv, frontend::kPsxVertSpvLen, SDL_GPU_SHADERSTAGE_VERTEX, 0, 1});
    const GpuShaderHandle psx_fs = CreateSpvShader(
        {frontend::kPsxFragSpv, frontend::kPsxFragSpvLen, SDL_GPU_SHADERSTAGE_FRAGMENT, 3, 1});
    const GpuShaderHandle clr_vs = CreateSpvShader(
        {frontend::kClearVertSpv, frontend::kClearVertSpvLen, SDL_GPU_SHADERSTAGE_VERTEX, 0, 1});
    const GpuShaderHandle clr_fs = CreateSpvShader(
        {frontend::kClearFragSpv, frontend::kClearFragSpvLen, SDL_GPU_SHADERSTAGE_FRAGMENT, 0, 0});
    if (psx_vs && psx_fs && clr_vs && clr_fs)
    {
        ActiveGpu().psx_pipe = CreatePsxPipeline(psx_vs.Get(), psx_fs.Get());
        ActiveGpu().clear_pipe = CreateClearPipeline(clr_vs.Get(), clr_fs.Get());
    }
    return ActiveGpu().psx_pipe && ActiveGpu().clear_pipe;
}

bool SetDriverVsync(bool enable, bool allow_immediate)
{
    SDL_GPUDevice* dev = ActiveGpu().device.get();
    if (dev == nullptr || !ActiveGpu().window_claim || ActiveGpu().window == nullptr)
    {
        return false;
    }
    SDL_GPUPresentMode mode = SDL_GPU_PRESENTMODE_VSYNC;
    if (!enable)
    {
        if (SDL_WindowSupportsGPUPresentMode(dev, ActiveGpu().window, SDL_GPU_PRESENTMODE_MAILBOX))
        {
            mode = SDL_GPU_PRESENTMODE_MAILBOX;
        }
        else if (allow_immediate && SDL_WindowSupportsGPUPresentMode(dev, ActiveGpu().window,
                                                                     SDL_GPU_PRESENTMODE_IMMEDIATE))
        {
            mode = SDL_GPU_PRESENTMODE_IMMEDIATE;
        }
    }
    if (static_cast<int>(mode) == ActiveGpu().applied_present_mode)
    {
        return enable;
    }
    if (!SDL_SetGPUSwapchainParameters(dev, ActiveGpu().window, SDL_GPU_SWAPCHAINCOMPOSITION_SDR,
                                       mode))
    {
        return false;
    }
    ActiveGpu().applied_present_mode = static_cast<int>(mode);
    return enable;
}

void ReleaseGpuResources()
{
    SDL_WaitForGPUIdle(ActiveGpu().device.get());
    for (GpuFenceHandle& fence : ActiveGpu().frame_fences)
    {
        fence.Reset();
    }
    ActiveGpu().readback_fence.Reset();
    ActiveGpu().readback_count = 0;
    ActiveGpu().readback_used = 0;
    ActiveGpu().psx_pipe.Reset();
    ReleaseMsaaPipelines();
    ActiveGpu().clear_pipe.Reset();
    ActiveGpu().present_pipe.Reset();
    ActiveGpu().present_pipe_format = SDL_GPU_TEXTUREFORMAT_INVALID;
    for (PostPassResource& slot : ActiveGpu().post_passes)
    {
        slot.Reset();
    }
    ActiveGpu().present_tex.Reset();
    ActiveGpu().present_tex_w = 0;
    ActiveGpu().present_tex_h = 0;
    ActiveGpu().rgb24_tex.Reset();
    ActiveGpu().rgb24_tex_w = 0;
    ActiveGpu().rgb24_tex_h = 0;
    ActiveGpu().composite_tex.Reset();
    ActiveGpu().composite_tex_w = 0;
    ActiveGpu().composite_tex_h = 0;
    ActiveGpu().composite_tex_format = SDL_GPU_TEXTUREFORMAT_INVALID;
    ActiveGpu().vram_1x.Reset();
    ActiveGpu().vram_sample.Reset();
    ReleaseScaledTargets();
    ReleaseTexScaleCache();
    ActiveGpu().sampler.Reset();
    ActiveGpu().linear_sampler.Reset();
    ActiveGpu().vbuf.Reset();
    ActiveGpu().ibuf.Reset();
    ActiveGpu().clear_vbuf.Reset();
    ActiveGpu().vtx_transfer.Reset();
    ActiveGpu().upload_transfer.Reset();
    ActiveGpu().download_transfer.Reset();
    ActiveGpu().upload_used = 0;
    ActiveGpu().upload_needs_cycle = true;
    ReleaseRgb24Shadow();
}

bool CreateDeviceAndSwapchain(SDL_Window* window, bool headless)
{
    const char* debug_env = core::GetEnv("BOF3_GPU_DEBUG");
    const bool debug_mode = debug_env != nullptr && debug_env[0] == '1';
    ActiveGpu().device.reset(SDL_CreateGPUDevice(SDL_GPU_SHADERFORMAT_SPIRV, debug_mode, "vulkan"));
    if (!ActiveGpu().device)
    {
        const char* sdl_err = SDL_GetError();
        core::Log::Error("psyz", "SDL_CreateGPUDevice: {}", sdl_err);
        SetHostInitError(std::format(
            "Vulkan graphics driver is unavailable ({}). Install or update Vulkan drivers.",
            sdl_err));
        return false;
    }
    core::Log::Info("psyz", "SDL_GPU with driver {}",
                    SDL_GetGPUDeviceDriver(ActiveGpu().device.get()));

    ActiveGpu().headless_mode = headless;
    ActiveGpu().window = headless ? nullptr : window;
    ActiveGpu().window_claim.Reset();
    if (ActiveGpu().window == nullptr)
    {
        return true;
    }

    if (SDL_ClaimWindowForGPUDevice(ActiveGpu().device.get(), ActiveGpu().window))
    {
        ActiveGpu().window_claim.Reset(ActiveGpu().device.get(), ActiveGpu().window);
    }
    else
    {
        core::Log::Warn("psyz", "no swapchain, presentation disabled: {}", SDL_GetError());
    }
    return true;
}

}

GpuContext& ActiveGpu()
{
    return s_active_gpu;
}

SDL_GPUCommandBuffer* AcquireCmd()
{
    if (ActiveGpu().cmd == nullptr && ActiveGpu().device)
    {
        ActiveGpu().cmd = SDL_AcquireGPUCommandBuffer(ActiveGpu().device.get());
        if (ActiveGpu().cmd == nullptr)
        {
            core::Log::Error("psyz", "SDL_AcquireGPUCommandBuffer: {}", SDL_GetError());
        }
    }
    return ActiveGpu().cmd;
}

namespace
{
void ResetSubmittedCmd()
{
    ActiveGpu().cmd = nullptr;
    ActiveGpu().upload_used = 0;
    ActiveGpu().upload_needs_cycle = true;
    ResetTexScaleTransferCursor();
}

void WaitFence(SDL_GPUDevice* dev, const GpuFenceHandle& fence)
{
    if (fence)
    {
        SDL_GPUFence* raw = fence.Get();
        SDL_WaitForGPUFences(dev, true, &raw, 1);
    }
}
} // namespace

void SubmitCmd()
{
    if (ActiveGpu().cmd != nullptr)
    {
        SDL_SubmitGPUCommandBuffer(ActiveGpu().cmd);
        ResetSubmittedCmd();
    }
}

void SubmitCmdAndWait()
{
    if (ActiveGpu().cmd == nullptr)
    {
        return;
    }
    SDL_GPUDevice* dev = ActiveGpu().device.get();
    const GpuFenceHandle fence(dev, SDL_SubmitGPUCommandBufferAndAcquireFence(ActiveGpu().cmd));
    ResetSubmittedCmd();
    WaitFence(dev, fence);
}

void SubmitFrame()
{
    if (ActiveGpu().cmd == nullptr)
    {
        return;
    }
    if (ActiveGpu().window_claim)
    {
        SubmitCmd();
        return;
    }
    SDL_GPUDevice* dev = ActiveGpu().device.get();
    GpuFenceHandle& fence = ActiveGpu().frame_fences[ActiveGpu().frame_fence_idx];
    WaitFence(dev, fence);
    fence.Reset(dev, SDL_SubmitGPUCommandBufferAndAcquireFence(ActiveGpu().cmd));
    ResetSubmittedCmd();
    ActiveGpu().frame_fence_idx = (ActiveGpu().frame_fence_idx + 1) % kMaxFramesInFlight;
}

namespace
{
SDL_GPUGraphicsPipeline*
EnsureCachedFullscreenPipeline(GpuPipelineHandle& pipe, SDL_GPUTextureFormat& cached_fmt,
                               const std::uint8_t** cached_spv, const std::uint8_t* frag_spv,
                               std::size_t frag_spv_len, SDL_GPUTextureFormat format,
                               std::uint32_t samplers)
{
    if (!ActiveGpu().device || format == SDL_GPU_TEXTUREFORMAT_INVALID)
    {
        return nullptr;
    }
    const bool same_spv = cached_spv == nullptr || *cached_spv == frag_spv;
    if (pipe && cached_fmt == format && same_spv)
    {
        return pipe.Get();
    }
    const GpuShaderHandle vs =
        CreateSpvShader({frontend::kPresentVertSpv, frontend::kPresentVertSpvLen,
                         SDL_GPU_SHADERSTAGE_VERTEX, 0, 0});
    const GpuShaderHandle fs =
        CreateSpvShader({frag_spv, frag_spv_len, SDL_GPU_SHADERSTAGE_FRAGMENT, samplers, 1});
    pipe = (vs && fs) ? CreatePresentPipeline(vs.Get(), fs.Get(), format) : GpuPipelineHandle{};
    cached_fmt = pipe ? format : SDL_GPU_TEXTUREFORMAT_INVALID;
    if (cached_spv != nullptr)
    {
        *cached_spv = pipe ? frag_spv : nullptr;
    }
    return pipe.Get();
}

std::array<bool, kPostSlotCount> ComputeWantedPostSlots() noexcept
{
    const GpuContext& g = ActiveGpu();
    const bool want_fxaa = (g.post_aa_mode == PostAaMode::Fxaa);
    const bool want_smaa = (g.post_aa_mode == PostAaMode::Smaa);
    const bool want_disp_post = (g.display_effect != DisplayEffect::None);
    const bool want_disp_mid = (g.display_effect == DisplayEffect::NtscCrt ||
                                g.display_effect == DisplayEffect::NtscCrtHeavy);
    const bool want_fsr = (g.present_shader == static_cast<int>(OutputFilter::Fsr1));
    std::array<bool, kPostSlotCount> want{};
    want[static_cast<std::size_t>(PostSlot::Downsample)] = (g.aa_mode == AntiAliasMode::Ssaa2x);
    want[static_cast<std::size_t>(PostSlot::Chroma)] = g.chroma_smooth;
    want[static_cast<std::size_t>(PostSlot::Deband)] =
        (g.dither_setting == static_cast<int>(DitherMode::Deband));
    want[static_cast<std::size_t>(PostSlot::Fxaa)] = want_fxaa;
    want[static_cast<std::size_t>(PostSlot::SmaaEdge)] = want_smaa;
    want[static_cast<std::size_t>(PostSlot::SmaaWeight)] = want_smaa;
    want[static_cast<std::size_t>(PostSlot::SmaaBlend)] = want_smaa;
    want[static_cast<std::size_t>(PostSlot::FsrEasu)] = want_fsr;
    want[static_cast<std::size_t>(PostSlot::FsrRcas)] = want_fsr;
    want[static_cast<std::size_t>(PostSlot::DisplayPre)] = want_disp_post;
    want[static_cast<std::size_t>(PostSlot::DisplayMid)] = want_disp_mid;
    want[static_cast<std::size_t>(PostSlot::DisplayPost)] = want_disp_post;
    return want;
}
}

PostPassResource& PostPass(PostSlot slot) noexcept
{
    return ActiveGpu().post_passes[static_cast<std::size_t>(slot)];
}

SDL_GPUGraphicsPipeline* EnsurePresentPipeline(SDL_GPUTextureFormat format)
{
    return EnsureCachedFullscreenPipeline(ActiveGpu().present_pipe, ActiveGpu().present_pipe_format,
                                          nullptr, frontend::kPresentFragSpv,
                                          frontend::kPresentFragSpvLen, format, 1U);
}

SDL_GPUGraphicsPipeline* EnsurePostPipeline(PostPassResource& slot, const std::uint8_t* spv,
                                            std::size_t spv_len, SDL_GPUTextureFormat format,
                                            std::uint32_t samplers)
{
    return EnsureCachedFullscreenPipeline(slot.pipe, slot.pipe_format, &slot.pipe_spv, spv, spv_len,
                                          format, samplers);
}

SDL_GPUTexture* CreateTexture2D(SDL_GPUDevice* dev, unsigned w, unsigned h,
                                SDL_GPUTextureFormat format, SDL_GPUTextureUsageFlags usage)
{
    SDL_GPUTextureCreateInfo info{};
    info.type = SDL_GPU_TEXTURETYPE_2D;
    info.format = format;
    info.usage = usage;
    info.width = w;
    info.height = h;
    info.layer_count_or_depth = 1;
    info.num_levels = 1;
    info.sample_count = SDL_GPU_SAMPLECOUNT_1;
    return SDL_CreateGPUTexture(dev, &info);
}

SDL_GPUTexture* CreateMsaaTexture2D(SDL_GPUDevice* dev, unsigned w, unsigned h,
                                    SDL_GPUTextureFormat format, SDL_GPUSampleCount samples)
{
    SDL_GPUTextureCreateInfo info{};
    info.type = SDL_GPU_TEXTURETYPE_2D;
    info.format = format;
    info.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
    info.width = w;
    info.height = h;
    info.layer_count_or_depth = 1;
    info.num_levels = 1;
    info.sample_count = samples;
    return SDL_CreateGPUTexture(dev, &info);
}

unsigned SampleCountMultiplier(SDL_GPUSampleCount samples) noexcept
{
    constexpr unsigned kSamples4 = 4U;
    constexpr unsigned kSamples8 = 8U;
    if (samples == SDL_GPU_SAMPLECOUNT_2)
    {
        return 2U;
    }
    if (samples == SDL_GPU_SAMPLECOUNT_4)
    {
        return kSamples4;
    }
    if (samples == SDL_GPU_SAMPLECOUNT_8)
    {
        return kSamples8;
    }
    return 1U;
}

SDL_GPUSampleCount ResolveMsaaSampleCount() noexcept
{
    const GpuContext& g = ActiveGpu();
    if (!g.device || (g.aa_mode != AntiAliasMode::Msaa2x && g.aa_mode != AntiAliasMode::Msaa4x))
    {
        return SDL_GPU_SAMPLECOUNT_1;
    }
    SDL_GPUDevice* dev = g.device.get();
    constexpr SDL_GPUTextureFormat kFmt = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    if (g.aa_mode == AntiAliasMode::Msaa4x &&
        SDL_GPUTextureSupportsSampleCount(dev, kFmt, SDL_GPU_SAMPLECOUNT_4))
    {
        return SDL_GPU_SAMPLECOUNT_4;
    }
    if (SDL_GPUTextureSupportsSampleCount(dev, kFmt, SDL_GPU_SAMPLECOUNT_2))
    {
        return SDL_GPU_SAMPLECOUNT_2;
    }
    return SDL_GPU_SAMPLECOUNT_1;
}

bool HasDisplayTarget() noexcept
{
    return static_cast<bool>(ActiveGpu().display_nx) && ActiveGpu().display_nx_scale > 0U;
}

unsigned ActiveRenderScale() noexcept
{
    return HasDisplayTarget() ? ActiveGpu().display_nx_scale : 1U;
}

bool NeedsDisplayTarget(unsigned logical_res) noexcept
{
    const GpuContext& g = ActiveGpu();
    return logical_res > 1U || g.aa_mode != AntiAliasMode::Off || g.color_24bit ||
           g.tex_3d_filter != 0 || g.dither_setting != 0 || g.texture_scale > 1;
}

unsigned TargetRenderScaleFor(unsigned logical_res) noexcept
{
    unsigned scale = logical_res;
    if (ActiveGpu().aa_mode == AntiAliasMode::Ssaa2x)
    {
        scale = std::min(logical_res * 2U, kMaxInternalRes);
    }
    while (scale > 1U && static_cast<unsigned>(kVramWidth) * scale > kMaxTextureDim)
    {
        --scale;
    }
    return scale;
}

bool EnsureMsaaPipelines(SDL_GPUSampleCount samples)
{
    if (!ActiveGpu().device || samples == SDL_GPU_SAMPLECOUNT_1)
    {
        return false;
    }
    if (ActiveGpu().psx_msaa_pipe && ActiveGpu().msaa_seed_pipe &&
        ActiveGpu().msaa_pipe_samples == samples)
    {
        return true;
    }
    const GpuShaderHandle psx_vs = CreateSpvShader(
        {frontend::kPsxVertSpv, frontend::kPsxVertSpvLen, SDL_GPU_SHADERSTAGE_VERTEX, 0, 1});
    const GpuShaderHandle psx_fs = CreateSpvShader(
        {frontend::kPsxFragSpv, frontend::kPsxFragSpvLen, SDL_GPU_SHADERSTAGE_FRAGMENT, 3, 1});
    const GpuShaderHandle seed_vs =
        CreateSpvShader({frontend::kPresentVertSpv, frontend::kPresentVertSpvLen,
                         SDL_GPU_SHADERSTAGE_VERTEX, 0, 0});
    const GpuShaderHandle seed_fs =
        CreateSpvShader({frontend::kPresentFragSpv, frontend::kPresentFragSpvLen,
                         SDL_GPU_SHADERSTAGE_FRAGMENT, 1, 1});
    if (!psx_vs || !psx_fs || !seed_vs || !seed_fs)
    {
        return false;
    }
    ActiveGpu().psx_msaa_pipe = CreatePsxPipeline(psx_vs.Get(), psx_fs.Get(), samples);
    ActiveGpu().msaa_seed_pipe = CreatePresentPipeline(
        seed_vs.Get(), seed_fs.Get(), SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, samples);
    ActiveGpu().msaa_pipe_samples =
        (ActiveGpu().psx_msaa_pipe && ActiveGpu().msaa_seed_pipe) ? samples : SDL_GPU_SAMPLECOUNT_1;
    return ActiveGpu().psx_msaa_pipe && ActiveGpu().msaa_seed_pipe;
}

void ReleaseMsaaPipelines()
{
    ActiveGpu().psx_msaa_pipe.Reset();
    ActiveGpu().msaa_seed_pipe.Reset();
    ActiveGpu().msaa_pipe_samples = SDL_GPU_SAMPLECOUNT_1;
}

SDL_GPUTexture* EnsurePostTarget(PostPassResource& slot, unsigned w, unsigned h)
{
    if (!ActiveGpu().device || w == 0U || h == 0U)
    {
        return nullptr;
    }
    if (slot.target && slot.target_w == w && slot.target_h == h)
    {
        return slot.target.Get();
    }
    SDL_GPUDevice* dev = ActiveGpu().device.get();
    slot.target.Reset(
        dev, CreateTexture2D(dev, w, h, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
                             SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER));
    slot.target_w = slot.target ? w : 0U;
    slot.target_h = slot.target ? h : 0U;
    return slot.target.Get();
}

void ReleaseUnusedPostPasses()
{
    const std::array<bool, kPostSlotCount> want = ComputeWantedPostSlots();
    bool any_drop = false;
    for (std::size_t i = 0; i < kPostSlotCount; ++i)
    {
        const PostPassResource& slot = ActiveGpu().post_passes[i];
        if (!want[i] && (slot.pipe || slot.target))
        {
            any_drop = true;
            break;
        }
    }
    if (!any_drop)
    {
        return;
    }
    if (ActiveGpu().device && ActiveGpu().init_ok && ActiveGpu().cmd == nullptr)
    {
        SDL_WaitForGPUIdle(ActiveGpu().device.get());
    }
    for (std::size_t i = 0; i < kPostSlotCount; ++i)
    {
        if (!want[i])
        {
            ActiveGpu().post_passes[i].Reset();
        }
    }
}

void ConfigureVSync(double target_fps)
{
    if (ActiveGpu().vsync_mode == PSYZ_VSYNC_OFF || ActiveGpu().vsync_mode == PSYZ_VSYNC_LIMITLESS)
    {
        SetDriverVsync(false, true);
        ActiveGpu().use_driver_vsync = false;
        return;
    }
    ActiveGpu().use_driver_vsync = SetDriverVsync(true, false);
    if (ActiveGpu().use_driver_vsync)
    {
        SDL_DisplayID display_id =
            ActiveGpu().window != nullptr ? SDL_GetDisplayForWindow(ActiveGpu().window) : 0;
        if (display_id == 0)
        {
            display_id = SDL_GetPrimaryDisplay();
        }
        const SDL_DisplayMode* mode = SDL_GetCurrentDisplayMode(display_id);
        const double detected =
            (mode != nullptr && mode->refresh_rate > 0.0F) ? mode->refresh_rate : kDefaultMonitorHz;
        core::Log::Info("psyz", "using native {:.2f} Hz driver VSync (sim target {:.2f} Hz)",
                        detected, target_fps);
    }
}

void UpdateTargetFramerate(double fps)
{
    ActiveGpu().target_fps = fps;
    ActiveGpu().target_frame_us = kMicrosPerSecond / fps;
    ActiveGpu().last_frame_time = SDL_GetPerformanceCounter();
    ConfigureVSync(fps);
}

bool InitGpuDevice(SDL_Window* window, bool headless)
{
    if (ActiveGpu().initialized)
    {
        return ActiveGpu().init_ok;
    }
    ActiveGpu().initialized = true;
    if (!CreateDeviceAndSwapchain(window, headless) || !CreateBuffersAndTextures() ||
        !CreatePipelines())
    {
        return false;
    }
    ActiveGpu().perf_freq = SDL_GetPerformanceFrequency();
    ActiveGpu().last_frame_time = SDL_GetPerformanceCounter();
    ActiveGpu().finish_time = ActiveGpu().last_frame_time;
    ActiveGpu().vsync_mode = ActiveGpu().pending_vsync_mode;
    ActiveGpu().vsync_dirty = false;
    UpdateTargetFramerate(kNtscFps);
    ActiveGpu().init_ok = true;
    if (ActiveGpu().overlay_hooks != nullptr)
    {
        ActiveGpu().overlay_hooks->OnInit(ActiveGpu().window, ActiveGpu().device.get());
    }
    return true;
}

void ShutdownGpuDevice()
{
    if (ActiveGpu().overlay_hooks != nullptr)
    {
        ActiveGpu().overlay_hooks->OnDestroy();
    }
    if (ActiveGpu().device)
    {
        ReleaseGpuResources();
        ActiveGpu().window_claim.Reset();
        ActiveGpu().device.reset();
    }
    ActiveGpu().window = nullptr;
    ActiveGpu().initialized = false;
    ActiveGpu().init_ok = false;
    ActiveGpu().swapchain_acquire_warned = false;
    ActiveGpu().applied_present_mode = -1;
    ClearUploadCache();
    ActiveGpu().upload_total = 0U;
    ActiveGpu().upload_skips = 0U;
}

void ResetGpuState()
{
    ActiveGpu().cur_tpage = 0;
    ActiveGpu().internal_res = 1U;
    ActiveGpu().pending_internal_res = 1U;
    ClearUploadCache();
}

void GpuNotifyWindowResized(int width, int height)
{
    ActiveGpu().win_w = width;
    ActiveGpu().win_h = height;
}

void GpuNotifyDisplayChanged()
{
    if (ActiveGpu().init_ok)
    {
        ActiveGpu().vsync_dirty = true;
    }
}

void GpuPrepareForSurfaceChange()
{
    if (!ActiveGpu().device || !ActiveGpu().init_ok)
    {
        return;
    }
    Draw_FlushBuffer();
    SubmitCmdAndWait();
    SDL_WaitForGPUIdle(ActiveGpu().device.get());
}

void ApplyPendingDisplaySettings()
{
    ApplyPendingHostFullscreen();
    if (!ActiveGpu().device || !ActiveGpu().init_ok || !ActiveGpu().vsync_dirty)
    {
        return;
    }
    GpuPrepareForSurfaceChange();
    ActiveGpu().vsync_dirty = false;
    ActiveGpu().vsync_mode = ActiveGpu().pending_vsync_mode;
    ConfigureVSync(ActiveGpu().target_fps);
}

PresentRect DrawableSafeArea(int width, int height) noexcept
{
    const GpuContext& gpu = ActiveGpu();
    const PresentRect full{0, 0, width, height};
    if (gpu.window == nullptr || (!gpu.widescreen_auto && psx::WidescreenHostExtraCols() == 0))
    {
        return full;
    }
    SDL_Rect safe{};
    int window_w = 0;
    int window_h = 0;
    if (!SDL_GetWindowSize(gpu.window, &window_w, &window_h) ||
        !SDL_GetWindowSafeArea(gpu.window, &safe))
    {
        return full;
    }
    const PresentRect bounds{safe.x, safe.y, safe.w, safe.h};
    return MapSafeAreaToDrawable(bounds, window_w, window_h, width, height);
}

void ApplyPendingWidescreen()
{
    GpuContext& gpu = ActiveGpu();
    if (!gpu.widescreen_pending && !gpu.widescreen_auto)
    {
        return;
    }
    gpu.widescreen_pending = false;
    if (!gpu.widescreen_auto)
    {
        SetWidescreenExtraCols(gpu.pending_widescreen_extra_cols);
        return;
    }
    if (gpu.headless_mode || gpu.win_w <= 0 || gpu.win_h <= 0)
    {
        SetWidescreenExtraCols(0);
        return;
    }
    const float horiz = static_cast<float>(gpu.disp_horiz) / kBaseHorizRange;
    float base_aspect = kAspectFourThirds * horiz;
    if (gpu.present_aspect_mode == AspectMode::ConsolePar)
    {
        base_aspect = ConsoleDisplayAspect(gpu.disp_horiz, gpu.disp_v_lines, gpu.display_pal);
    }
    const PresentRect safe = DrawableSafeArea(gpu.win_w, gpu.win_h);
    SetWidescreenExtraCols(ResolveWidescreenExtraCols(safe.w, safe.h, base_aspect));
}

void ApplyDisplayPendingChanges()
{
    if (!ActiveGpu().device && !InitPlatform())
    {
        return;
    }
    ApplyPendingInternalRes();
    if (ActiveGpu().cur_disp_w != ActiveGpu().disp_w ||
        ActiveGpu().cur_disp_h != ActiveGpu().disp_h)
    {
        ActiveGpu().cur_disp_w = ActiveGpu().disp_w;
        ActiveGpu().cur_disp_h = ActiveGpu().disp_h;
    }
}

}

namespace
{
constexpr int kDitherOffMode = 1;
constexpr int kDitherOnMode = 2;
constexpr int kVsyncOffMode = 1;
constexpr int kVsyncOnMode = 2;
constexpr int kVsyncLimitlessMode = 3;
}

using namespace gpu_detail;

void SetOverlayHooks(IOverlayHooks* hooks)
{
    ActiveGpu().overlay_hooks = hooks;
    if (hooks != nullptr && ActiveGpu().device)
    {
        hooks->OnInit(ActiveGpu().window, ActiveGpu().device.get());
    }
}

void SetInternalResolution(std::uint32_t scale)
{
    PsxBackend_VideoSetInternalResolution(scale);
}

std::uint32_t GetInternalResolution()
{
    return PsxBackend_VideoGetInternalResolution();
}

void SetAspectMode(int mode)
{
    constexpr int kMaxAspectMode = static_cast<int>(AspectMode::ConsolePar);
    const int clamped = core::Clamp(mode, 0, kMaxAspectMode);
    ActiveGpu().present_aspect_mode = static_cast<AspectMode>(clamped);
    ActiveGpu().aspect_mode = PSYZ_ASPECT_DISPLAY;
}

int ResolveWidescreenExtraCols(int width, int height, float base_aspect) noexcept
{
    if (width <= 0 || height <= 0 || !std::isfinite(base_aspect) || base_aspect <= 0.0F)
    {
        return 0;
    }
    const double aspect = static_cast<double>(width) / static_cast<double>(height);
    const double extra = (aspect / static_cast<double>(base_aspect) - 1.0) *
                         (static_cast<double>(kWideBaseWidth) / 2.0);
    const double limit = static_cast<double>(psx::kMaxWidescreenExtraCols);
    return static_cast<int>(std::lround(core::Clamp(extra, 0.0, limit)));
}

void SetWidescreenMode(int extra_cols, bool automatic)
{
    ActiveGpu().widescreen_auto = automatic;
    ActiveGpu().widescreen_pending = true;
    ActiveGpu().pending_widescreen_extra_cols = extra_cols;
}

void SetWidescreenExtraCols(int extra_cols)
{
    const int clamped = core::Clamp(extra_cols, 0, psx::kMaxWidescreenExtraCols);
    if (psx::WidescreenHostExtraCols() == clamped)
    {
        return;
    }
    Draw_FlushBuffer();
    if (ActiveGpu().device && (ActiveGpu().wide_target || ActiveGpu().wide_dst))
    {
        SubmitCmdAndWait();
        SDL_WaitForGPUIdle(ActiveGpu().device.get());
        ReleaseWideTargets();
    }
    psx::SetWidescreenHostExtraCols(clamped);
    if (clamped == 0)
    {
        ActiveGpu().display_target_dirty = true;
        ApplyPendingInternalRes();
    }
}

int GetWidescreenExtraCols()
{
    return psx::WidescreenHostExtraCols();
}

void SetPresentLinearFilter(bool linear)
{
    ActiveGpu().present_linear = linear;
}

void SetOutputFilter(int mode)
{
    const int clamped = core::Clamp(mode, 0, kOutputFilterMax);
    if (ActiveGpu().present_shader == clamped)
    {
        return;
    }
    ActiveGpu().present_shader = clamped;
    ReleaseUnusedPostPasses();
}

void SetPresentShader(int preset)
{
    SetOutputFilter(preset);
}

void SetPostAaMode(int mode)
{
    const auto next = static_cast<PostAaMode>(core::Clamp(mode, 0, kPostAaModeMax));
    if (ActiveGpu().post_aa_mode == next)
    {
        return;
    }
    ActiveGpu().post_aa_mode = next;
    ReleaseUnusedPostPasses();
}

void SetDisplayEffect(int mode)
{
    const auto next = static_cast<DisplayEffect>(core::Clamp(mode, 0, kDisplayEffectMax));
    if (ActiveGpu().display_effect == next)
    {
        return;
    }
    ActiveGpu().display_effect = next;
    ReleaseUnusedPostPasses();
}

void SetTexturePolicy(int mode)
{
    const auto next = static_cast<TexturePolicy>(core::Clamp(mode, 0, kTexturePolicyMax));
    if (ActiveGpu().texture_policy == next)
    {
        return;
    }
    Draw_FlushBuffer();
    ActiveGpu().texture_policy = next;
}

void SetPostFilter(int mode)
{
    constexpr std::array<std::pair<PostAaMode, DisplayEffect>, 10> kLegacyMap = {{
        {PostAaMode::None, DisplayEffect::None},
        {PostAaMode::Fxaa, DisplayEffect::None},
        {PostAaMode::None, DisplayEffect::Crt},
        {PostAaMode::Fxaa, DisplayEffect::Crt},
        {PostAaMode::Smaa, DisplayEffect::None},
        {PostAaMode::None, DisplayEffect::CrtHeavy},
        {PostAaMode::None, DisplayEffect::Ntsc},
        {PostAaMode::None, DisplayEffect::Lcd},
        {PostAaMode::Smaa, DisplayEffect::Crt},
        {PostAaMode::Smaa, DisplayEffect::CrtHeavy},
    }};
    const int clamped = core::Clamp(mode, 0, kPostFilterMax);
    const auto next = static_cast<PostFilter>(clamped);
    const auto [aa, eff] = kLegacyMap[static_cast<std::size_t>(clamped)];
    if (ActiveGpu().post_filter == next && ActiveGpu().post_aa_mode == aa &&
        ActiveGpu().display_effect == eff)
    {
        return;
    }
    ActiveGpu().post_filter = next;
    ActiveGpu().post_aa_mode = aa;
    ActiveGpu().display_effect = eff;
    ReleaseUnusedPostPasses();
}

void SetDitherMode(int mode)
{
    const int clamped = core::Clamp(mode, 0, kDitherModeMax);
    const bool next_force = (clamped == kDitherOnMode);
    const PsyzDitherMode next_mode =
        (clamped == kDitherOffMode || clamped == static_cast<int>(DitherMode::Deband))
            ? PSYZ_DITHER_OFF
            : PSYZ_DITHER_AUTO;
    if (clamped == ActiveGpu().dither_setting && next_force == ActiveGpu().dither_force_on &&
        next_mode == ActiveGpu().dither_mode)
    {
        return;
    }
    Draw_FlushBuffer();
    ActiveGpu().dither_setting = clamped;
    ActiveGpu().dither_force_on = next_force;
    ActiveGpu().dither_mode = next_mode;
    ActiveGpu().display_target_dirty = true;
    ReleaseUnusedPostPasses();
    ApplyPendingInternalRes();
}

void SetColor24Bit(bool enabled)
{
    if (ActiveGpu().color_24bit == enabled)
    {
        return;
    }
    Draw_FlushBuffer();
    ActiveGpu().color_24bit = enabled;
    ActiveGpu().display_target_dirty = true;
    ApplyPendingInternalRes();
}

void SetChromaSmoothing(bool enabled)
{
    if (ActiveGpu().chroma_smooth == enabled)
    {
        return;
    }
    ActiveGpu().chroma_smooth = enabled;
    ReleaseUnusedPostPasses();
}

void SetAntiAliasMode(int mode)
{
    const auto next = static_cast<AntiAliasMode>(core::Clamp(mode, 0, kAntiAliasModeMax));
    if (ActiveGpu().aa_mode == next)
    {
        return;
    }
    Draw_FlushBuffer();
    ActiveGpu().aa_mode = next;
    ActiveGpu().display_target_dirty = true;
    ReleaseUnusedPostPasses();
    ApplyPendingInternalRes();
}

int GetAntiAliasMode()
{
    return static_cast<int>(ActiveGpu().aa_mode);
}

void SetTextureFilter(int mode)
{
    const int clamped = core::Clamp(mode, 0, kTextureFilterMax);
    if (ActiveGpu().tex_3d_filter == clamped)
    {
        return;
    }
    Draw_FlushBuffer();
    ActiveGpu().tex_3d_filter = clamped;
    ActiveGpu().display_target_dirty = true;
    ApplyPendingInternalRes();
}

void SetTexture3DFilter(int mode)
{
    SetTextureFilter(mode);
}

void SetTextureScale(int scale)
{
    const int normalized = NormalizeTextureScale(scale);
    if (ActiveGpu().texture_scale == normalized)
    {
        return;
    }
    Draw_FlushBuffer();
    ReleaseTexScaleCache();
    ActiveGpu().texture_scale = normalized;
    ActiveGpu().tex_scale_hits = 0U;
    ActiveGpu().tex_scale_misses = 0U;
    ActiveGpu().tex_scale_evictions = 0U;
    ActiveGpu().tex_scale_upload_us = 0.0;
    if (normalized > 0)
    {
        (void)EnsureRgb24Shadow();
    }
    else if (!ActiveGpu().display_rgb24)
    {
        ReleaseRgb24Shadow();
    }
    ActiveGpu().display_target_dirty = true;
    ApplyPendingInternalRes();
}

int GetTextureScale()
{
    return ActiveGpu().texture_scale;
}

void SetTextureScaleAlgo(int algo)
{
    const int clamped = core::Clamp(algo, 0, kTextureScaleAlgoMax);
    if (ActiveGpu().texture_scale_algo == clamped)
    {
        return;
    }
    Draw_FlushBuffer();
    ReleaseTexScaleCache();
    ActiveGpu().texture_scale_algo = clamped;
    ActiveGpu().tex_scale_hits = 0U;
    ActiveGpu().tex_scale_misses = 0U;
    ActiveGpu().tex_scale_evictions = 0U;
    ActiveGpu().tex_scale_upload_us = 0.0;
}

int GetTextureScaleAlgo()
{
    return ActiveGpu().texture_scale_algo;
}

void SetTextureScaleCacheBudgetBytes(std::uint64_t budget_bytes)
{
    constexpr std::uint64_t kMinBudgetBytes = 64ULL * 1024ULL;
    ActiveGpu().tex_scale_budget_bytes = std::max(budget_bytes, kMinBudgetBytes);
    if (ActiveGpu().tex_scale_cache_bytes > ActiveGpu().tex_scale_budget_bytes)
    {
        ReleaseTexScaleCache();
    }
}

std::uint64_t GetTextureScaleCacheBudgetBytes()
{
    return ActiveGpu().tex_scale_budget_bytes;
}

void SetFlashReduction(bool enabled)
{
    ActiveGpu().flash_reduction = enabled;
    if (!enabled)
    {
        ActiveGpu().frame_flash_peak = 0.0F;
        ActiveGpu().flash_damp_alpha = 0.0F;
    }
}

float GetFlashDampAlpha()
{
    return ActiveGpu().flash_damp_alpha;
}

DisplayViewport GetDisplayViewport()
{
    const SDL_Rect& r = ActiveGpu().last_dst_rect;
    return DisplayViewport{
        .x = r.x,
        .y = r.y,
        .w = r.w,
        .h = r.h,
        .disp_w = EffectiveDisplayWidth(),
        .disp_h = ActiveGpu().disp_h,
    };
}

psx::FrameInfo GetFrameInfo()
{
    const GpuContext& gpu = ActiveGpu();
    return psx::FrameInfo{
        .display_x = gpu.disp_x,
        .display_y = gpu.disp_y,
        .display_w = gpu.disp_w,
        .display_h = gpu.disp_h,
        .color_24bit = gpu.display_rgb24,
        .display_on = gpu.disp_on,
        .vsync = 0,
    };
}

const char* GetGpuDriverName()
{
    if (!ActiveGpu().device)
    {
        return "none";
    }
    const char* name = SDL_GetGPUDeviceDriver(ActiveGpu().device.get());
    return name != nullptr ? name : "unknown";
}

void SetVsyncMode(int mode)
{
    if (mode == kVsyncOffMode)
    {
        PsxBackend_VideoSetVsyncMode(PSYZ_VSYNC_OFF);
    }
    else if (mode == kVsyncOnMode)
    {
        PsxBackend_VideoSetVsyncMode(PSYZ_VSYNC_ON);
    }
    else if (mode == kVsyncLimitlessMode)
    {
        PsxBackend_VideoSetVsyncMode(PSYZ_VSYNC_LIMITLESS);
    }
    else
    {
        PsxBackend_VideoSetVsyncMode(PSYZ_VSYNC_AUTO);
    }
}

void SetDebugShowVram(bool show)
{
    if (ActiveGpu().debug_show_vram == show)
    {
        return;
    }
    ActiveGpu().debug_show_vram = show;
    if (show && !HasDisplayTarget())
    {
        ActiveGpu().display_target_dirty = true;
        ApplyPendingInternalRes();
    }
}

VideoConfigSnapshot GetVideoConfigSnapshot() noexcept
{
    const GpuContext& g = ActiveGpu();
    int vsync = kVsyncAuto;
    if (g.pending_vsync_mode == PSYZ_VSYNC_OFF)
    {
        vsync = kVsyncOff;
    }
    else if (g.pending_vsync_mode == PSYZ_VSYNC_ON)
    {
        vsync = kVsyncOn;
    }
    else if (g.pending_vsync_mode == PSYZ_VSYNC_LIMITLESS)
    {
        vsync = kVsyncLimitless;
    }
    return VideoConfigSnapshot{
        .internal_res = g.pending_internal_res,
        .aspect_mode = g.present_aspect_mode,
        .output_filter = g.present_shader,
        .post_filter = static_cast<int>(g.post_filter),
        .post_aa_mode = static_cast<int>(g.post_aa_mode),
        .display_effect = static_cast<int>(g.display_effect),
        .tex_3d_filter = g.tex_3d_filter,
        .texture_policy = static_cast<int>(g.texture_policy),
        .dither_mode = g.dither_setting,
        .color_24bit = g.color_24bit,
        .chroma_smooth = g.chroma_smooth,
        .aa_mode = static_cast<int>(g.aa_mode),
        .tex_scale_algo = g.texture_scale_algo,
        .present_linear = g.present_linear,
        .flash_reduction = g.flash_reduction,
        .vsync_mode = vsync,
    };
}

namespace
{

std::uint64_t ComputeGpuMemoryBytes() noexcept
{
    constexpr std::uint64_t kRgbaBytes = 4ULL;
    const auto add_tex = [](const GpuTextureHandle& tex, unsigned w, unsigned h,
                            unsigned mult = 1U) -> std::uint64_t
    {
        return tex ? (static_cast<std::uint64_t>(w) * static_cast<std::uint64_t>(h) * kRgbaBytes *
                      static_cast<std::uint64_t>(mult))
                   : 0ULL;
    };
    const auto& gpu = ActiveGpu();
    std::uint64_t bytes = psx::kCanonicalVramBytes;
    bytes += add_tex(gpu.vram_1x, kVramWidth, kVramHeight);
    bytes += add_tex(gpu.vram_sample, kVramWidth, kVramHeight);
    const unsigned disp_w = static_cast<unsigned>(kVramWidth) * gpu.display_nx_scale;
    const unsigned disp_h = static_cast<unsigned>(kVramHeight) * gpu.display_nx_scale;
    bytes += add_tex(gpu.display_nx, disp_w, disp_h);
    bytes += add_tex(gpu.dst_nx, disp_w, disp_h);
    bytes += add_tex(gpu.msaa_target, disp_w, disp_h, SampleCountMultiplier(gpu.msaa_samples));
    bytes += add_tex(gpu.wide_target, gpu.wide_target_w, gpu.wide_target_h);
    bytes += add_tex(gpu.wide_dst, gpu.wide_target_w, gpu.wide_target_h);
    bytes += add_tex(gpu.wide_msaa_target, gpu.wide_target_w, gpu.wide_target_h,
                     SampleCountMultiplier(gpu.msaa_samples));
    bytes += add_tex(gpu.present_tex, gpu.present_tex_w, gpu.present_tex_h);
    bytes += add_tex(gpu.rgb24_tex, gpu.rgb24_tex_w, gpu.rgb24_tex_h);
    bytes += add_tex(gpu.composite_tex, gpu.composite_tex_w, gpu.composite_tex_h);
    for (const PostPassResource& slot : gpu.post_passes)
    {
        bytes += add_tex(slot.target, slot.target_w, slot.target_h);
    }
    if (gpu.vbuf)
    {
        bytes += (kMaxVertices * sizeof(GpuVertex)) + (kMaxIndices * sizeof(std::uint16_t));
    }
    bytes += gpu.upload_transfer ? kVramBytes : 0ULL;
    bytes += gpu.download_transfer ? kVramBytes : 0ULL;
    bytes += gpu.tex_scale_cache_bytes;
    bytes +=
        gpu.tex_scale_transfer ? static_cast<std::uint64_t>(gpu.tex_scale_transfer_bytes) : 0ULL;
    return bytes;
}

}

VideoStats GetVideoStats()
{
    const auto& gpu = ActiveGpu();
    VideoStats out{};
    out.frame_time_ms = gpu.stats.last_frame_time_us / kMicrosPerMs;
    out.draw_time_ms = gpu.stats.last_draw_time_us / kMicrosPerMs;
    out.fps = out.frame_time_ms > 0.0 ? (kMsPerSecond / out.frame_time_ms) : 0.0;
    out.internal_res = gpu.internal_res;
    out.gpu_batches = gpu.last_batches;
    out.gpu_triangles = gpu.last_triangles;
    out.gpu_hazard_flushes = gpu.last_hazard_flushes;
    out.vram_used_bytes = ComputeGpuMemoryBytes();
    out.vram_upload_total = gpu.upload_total;
    out.vram_upload_skips = gpu.upload_skips;
    out.tex_scale_cache_hits = gpu.tex_scale_hits;
    out.tex_scale_cache_misses = gpu.tex_scale_misses;
    out.tex_scale_evictions = gpu.tex_scale_evictions;
    out.tex_scale_cache_bytes = gpu.tex_scale_cache_bytes;
    out.tex_scale_upload_us = gpu.tex_scale_upload_us;
    out.driver_vsync = gpu.stats.using_driver_vsync;
    out.display_on = gpu.disp_on;
    return out;
}

void ResetGpuForSoftReset()
{
    Draw_Reset();
    ClearUploadCache();
    ReleaseTexScaleCache();
    ActiveGpu().disp_on = false;
    ActiveGpu().display_rgb24 = false;
    ActiveGpu().rgb24_dirty = true;
    if (ActiveGpu().texture_scale > 0 && ActiveGpu().rgb24_shadow.size() == kVramPixels)
    {
        std::fill(ActiveGpu().rgb24_shadow.begin(), ActiveGpu().rgb24_shadow.end(),
                  static_cast<std::uint16_t>(0U));
        ActiveGpu().rgb24_shadow_valid = true;
        MarkShadowTilesValid({0, 0, kVramWidth, kVramHeight});
    }
    else
    {
        ReleaseRgb24Shadow();
    }
    ActiveGpu().draw_offset_x = 0;
    ActiveGpu().draw_offset_y = 0;
    ActiveGpu().area_start_x = 0;
    ActiveGpu().area_start_y = 0;
    ActiveGpu().area_end_x = kVramWidth - 1;
    ActiveGpu().area_end_y = kVramHeight - 1;
    ActiveGpu().scissor = {0, 0, kVramWidth, kVramHeight};
    if (ActiveGpu().init_ok && ActiveGpu().vram_1x)
    {
        const SDL_Rect full{0, 0, kVramWidth, kVramHeight};
        FillTargetRect(ActiveGpu().vram_1x.Get(), kVramWidth, kVramHeight, full, 0, 0, 0);
        MarkVramDirty(full);
        if (HasDisplayTarget())
        {
            const unsigned rs = ActiveRenderScale();
            FillTargetRect(ActiveGpu().display_nx.Get(), kVramWidth * rs, kVramHeight * rs,
                           ScaleRect(full, rs), 0, 0, 0);
            ActiveGpu().msaa_dirty = true;
        }
        if (ActiveGpu().wide_target)
        {
            FillTargetRect(ActiveGpu().wide_target.Get(), ActiveGpu().wide_target_w,
                           ActiveGpu().wide_target_h,
                           {0, 0, static_cast<int>(ActiveGpu().wide_target_w),
                            static_cast<int>(ActiveGpu().wide_target_h)},
                           0, 0, 0);
            ActiveGpu().wide_msaa_dirty = true;
        }
    }
}

void CSDL3Video::Present(bool flush_pending)
{
    ++m_presents;
    PresentDisplay(flush_pending);
}

void CSDL3Video::Reset()
{
    Draw_Reset();
}

void CSDL3Video::HardReset()
{
    ResetGpuForSoftReset();
}

void CSDL3Video::DisplayEnable(bool on)
{
    Draw_DisplayEnable(on ? 1U : 0U);
}

void CSDL3Video::DisplayArea(unsigned int x, unsigned int y)
{
    Draw_DisplayArea(x, y);
}

void CSDL3Video::DisplayHorizontalRange(unsigned int start, unsigned int end)
{
    Draw_DisplayHorizontalRange(start, end);
}

void CSDL3Video::DisplayVerticalRange(unsigned int start, unsigned int end)
{
    Draw_DisplayVerticalRange(start, end);
}

void CSDL3Video::SetDisplayMode(const psx::VideoDisplayMode& mode)
{
    Draw_SetDisplayMode(&mode);
}

void CSDL3Video::SetTexpageMode(const psx::VideoTexpageMode& mode)
{
    Draw_SetTexpageMode(&mode);
}

void CSDL3Video::SetTextureWindow(unsigned int mask_x, unsigned int mask_y, unsigned int off_x,
                                  unsigned int off_y)
{
    Draw_SetTextureWindow(mask_x, mask_y, off_x, off_y);
}

void CSDL3Video::SetAreaStart(int x, int y)
{
    Draw_SetAreaStart(x, y);
}

void CSDL3Video::SetAreaEnd(int x, int y)
{
    Draw_SetAreaEnd(x, y);
}

void CSDL3Video::SetOffset(int x, int y)
{
    Draw_SetOffset(x, y);
}

void CSDL3Video::SetMask(int set_mask, int check_mask)
{
    Draw_SetMask(set_mask, check_mask);
}

void CSDL3Video::ClearImage(const psx::VideoRect& rect, std::uint8_t r, std::uint8_t g,
                            std::uint8_t b)
{
    RECT raw{rect.x, rect.y, rect.w, rect.h};
    Draw_ClearImage(&raw, r, g, b);
}

void CSDL3Video::LoadImage(const psx::VideoRect& rect, const std::uint32_t* pixels)
{
    RECT raw{rect.x, rect.y, rect.w, rect.h};
    Draw_LoadImage(&raw, pixels);
}

void CSDL3Video::StoreImage(const psx::VideoRect& rect, std::uint32_t* pixels)
{
    RECT raw{rect.x, rect.y, rect.w, rect.h};
    Draw_StoreImage(&raw, pixels);
}

void CSDL3Video::MoveImage(const psx::VideoRect& rect, unsigned int dst_x, unsigned int dst_y)
{
    RECT raw{rect.x, rect.y, rect.w, rect.h};
    Draw_MoveImage(&raw, dst_x, dst_y);
}

int CSDL3Video::PushPrim(const std::uint32_t* packets, int max_len)
{
    return Draw_PushPrim(packets, max_len);
}

void CSDL3Video::FlushBuffer()
{
    Draw_FlushBuffer();
}

int CSDL3Video::ExequeSync()
{
    return Draw_ExequeSync();
}

psx::FrameInfo CSDL3Video::GetFrameInfo() const
{
    return frontend::GetFrameInfo();
}

bool CSDL3Video::CaptureSnapshot(std::vector<std::uint8_t>& vram_out,
                                 std::vector<std::uint8_t>& gpu_out)
{
    return CaptureVramAndGpuSnapshot(vram_out, gpu_out);
}

bool CSDL3Video::RestoreSnapshot(std::span<const std::uint8_t> vram_in,
                                 std::span<const std::uint8_t> gpu_in)
{
    return RestoreVramAndGpuSnapshot(vram_in, gpu_in);
}

CSDL3Video& DefaultVideo() noexcept
{
    static CSDL3Video s_video;
    return s_video;
}

} // namespace frontend

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    using namespace frontend::gpu_detail;

    int PsxBackend_VideoVSync(int mode)
    {
        (void)mode;
        return 0;
    }

    unsigned PsxBackend_VideoGetInternalResolution(void)
    {
        return ActiveGpu().internal_res;
    }

    int PsxBackend_VideoSetInternalResolution(unsigned multiplier)
    {
        if (multiplier > PSYZ_INTERNAL_RES_MAX)
        {
            return -1;
        }
        ActiveGpu().pending_internal_res = multiplier;
        return 0;
    }

    int PsxBackend_VideoSetAspectMode(PsyzAspectMode mode)
    {
        if (mode != PSYZ_ASPECT_DISPLAY && mode != PSYZ_ASPECT_SQUARE)
        {
            return -1;
        }
        ActiveGpu().aspect_mode = mode;
        return 0;
    }

    PsyzAspectMode PsxBackend_VideoGetAspectMode(void)
    {
        return ActiveGpu().aspect_mode;
    }

    PsyzSize PsxBackend_VideoGetDisplaySize(void)
    {
        if (!ActiveGpu().device)
        {
            InitPlatform();
        }
        if (ActiveGpu().simulated_display.w > 0 && ActiveGpu().simulated_display.h > 0)
        {
            return ActiveGpu().simulated_display;
        }
        PsyzSize out{0, 0};
        if (ActiveGpu().window != nullptr)
        {
            SDL_GetWindowSizeInPixels(ActiveGpu().window, &out.w, &out.h);
        }
        return out;
    }

    int PsxBackend_VideoSimulateDisplay(PsyzSize size)
    {
        if (size.w < 0 || size.h < 0 || (size.w == 0) != (size.h == 0))
        {
            return -1;
        }
        ActiveGpu().simulated_display = size;
        return 0;
    }

    int PsxBackend_VideoSetResolution(PsyzSize size)
    {
        ActiveGpu().res_request = size;
        return 0;
    }

    int PsxBackend_VideoSetAnchor(PsyzAnchor anchor)
    {
        ActiveGpu().anchor = anchor;
        return 0;
    }

    PsyzAnchor PsxBackend_VideoGetAnchor(void)
    {
        return ActiveGpu().anchor;
    }

    PsyzRect PsxBackend_VideoGetDrawArea(void)
    {
        return {0, 0, ActiveGpu().disp_w, ActiveGpu().disp_h};
    }

    int PsxBackend_VideoSetVsyncMode(PsyzVsyncMode mode)
    {
        if (mode == ActiveGpu().pending_vsync_mode && !ActiveGpu().vsync_dirty)
        {
            return 0;
        }
        ActiveGpu().pending_vsync_mode = mode;
        ActiveGpu().vsync_dirty = true;
        return 0;
    }

    PsyzVsyncMode PsxBackend_VideoGetVsyncMode(void)
    {
        return ActiveGpu().pending_vsync_mode;
    }

    int PsxBackend_VideoSetDitheringMode(PsyzDitherMode mode)
    {
        if (mode != PSYZ_DITHER_AUTO && mode != PSYZ_DITHER_OFF)
        {
            return -1;
        }
        if (ActiveGpu().dither_mode != mode)
        {
            Draw_FlushBuffer();
            ActiveGpu().dither_mode = mode;
        }
        return 0;
    }

    PsyzDitherMode PsxBackend_VideoGetDitheringMode(void)
    {
        return ActiveGpu().dither_mode;
    }

    int PsxBackend_VideoStats(PsyzVideoStats* stats)
    {
        if (stats == nullptr || !ActiveGpu().init_ok)
        {
            return -1;
        }
        *stats = ActiveGpu().stats;
        return 0;
    }
}
// NOLINTEND(readability-identifier-naming)
