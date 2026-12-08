#include "psx/host_platform.h"
#include "psx/shaders/psx_spv.h"
#include "psx/video.h"

#include "core/log.h"
#include "gpu_sdl3_internal.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace psx
{
namespace gpu_detail
{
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
    const SDL_GPUShaderFormat formats = SDL_GetGPUShaderFormats(dev);
    if ((formats & SDL_GPU_SHADERFORMAT_SPIRV) == 0U)
    {
        core::Log::Error("psyz", "SDL_GPU device does not support Vulkan SPIR-V shaders");
        return {};
    }
    SDL_GPUShaderCreateInfo info{};
    info.stage = desc.stage;
    info.format = SDL_GPU_SHADERFORMAT_SPIRV;
    info.code = desc.spv;
    info.code_size = desc.spv_len;
    info.entrypoint = "main";
    info.num_samplers = desc.samplers;
    info.num_uniform_buffers = desc.uniform_buffers;
    SDL_GPUShader* shader = SDL_CreateGPUShader(dev, &info);
    if (shader == nullptr)
    {
        core::Log::Error("psyz", "SDL_CreateGPUShader: {}", SDL_GetError());
        return {};
    }
    return {dev, shader};
}

GpuPipelineHandle CreatePsxPipeline(SDL_GPUShader* vs, SDL_GPUShader* fs)
{
    SDL_GPUDevice* dev = ActiveGpu().device.get();
    const SDL_GPUVertexBufferDescription vb_desc{
        .slot = 0,
        .pitch = sizeof(GpuVertex),
        .input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX,
        .instance_step_rate = 0,
    };
    const std::array<SDL_GPUVertexAttribute, 6> attribs = {{
        {0, 0, SDL_GPU_VERTEXELEMENTFORMAT_SHORT2, static_cast<Uint32>(offsetof(GpuVertex, x))},
        {1, 0, SDL_GPU_VERTEXELEMENTFORMAT_SHORT2, static_cast<Uint32>(offsetof(GpuVertex, u))},
        {2, 0, SDL_GPU_VERTEXELEMENTFORMAT_USHORT2, static_cast<Uint32>(offsetof(GpuVertex, clut))},
        {3, 0, SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4_NORM,
         static_cast<Uint32>(offsetof(GpuVertex, r))},
        {4, 0, SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4, static_cast<Uint32>(offsetof(GpuVertex, twin))},
        {5, 0, SDL_GPU_VERTEXELEMENTFORMAT_SHORT4, static_cast<Uint32>(offsetof(GpuVertex, u_min))},
    }};
    SDL_GPUColorTargetDescription target{};
    target.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    SDL_GPUGraphicsPipelineCreateInfo info{};
    info.vertex_shader = vs;
    info.fragment_shader = fs;
    info.vertex_input_state.vertex_buffer_descriptions = &vb_desc;
    info.vertex_input_state.num_vertex_buffers = 1;
    info.vertex_input_state.vertex_attributes = attribs.data();
    info.vertex_input_state.num_vertex_attributes = static_cast<Uint32>(attribs.size());
    info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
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

GpuPipelineHandle CreateClearPipeline(SDL_GPUShader* vs, SDL_GPUShader* fs)
{
    SDL_GPUDevice* dev = ActiveGpu().device.get();
    const SDL_GPUVertexBufferDescription vb_desc{
        .slot = 0,
        .pitch = sizeof(ClearVertex),
        .input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX,
        .instance_step_rate = 0,
    };
    const std::array<SDL_GPUVertexAttribute, 2> attribs = {{
        {0, 0, SDL_GPU_VERTEXELEMENTFORMAT_SHORT2, static_cast<Uint32>(offsetof(ClearVertex, x))},
        {1, 0, SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4_NORM,
         static_cast<Uint32>(offsetof(ClearVertex, r))},
    }};
    SDL_GPUColorTargetDescription target{};
    target.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    SDL_GPUGraphicsPipelineCreateInfo info{};
    info.vertex_shader = vs;
    info.fragment_shader = fs;
    info.vertex_input_state.vertex_buffer_descriptions = &vb_desc;
    info.vertex_input_state.num_vertex_buffers = 1;
    info.vertex_input_state.vertex_attributes = attribs.data();
    info.vertex_input_state.num_vertex_attributes = static_cast<Uint32>(attribs.size());
    info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLESTRIP;
    info.target_info.color_target_descriptions = &target;
    info.target_info.num_color_targets = 1;
    info.target_info.depth_stencil_format = SDL_GPU_TEXTUREFORMAT_INVALID;
    SDL_GPUGraphicsPipeline* pipe = SDL_CreateGPUGraphicsPipeline(dev, &info);
    if (pipe == nullptr)
    {
        core::Log::Error("psyz", "SDL_CreateGPUGraphicsPipeline (clear): {}", SDL_GetError());
        return {};
    }
    return {dev, pipe};
}

GpuPipelineHandle CreatePresentPipeline(SDL_GPUShader* vs, SDL_GPUShader* fs,
                                        SDL_GPUTextureFormat format)
{
    SDL_GPUDevice* dev = ActiveGpu().device.get();
    SDL_GPUColorTargetDescription target{};
    target.format = format;
    SDL_GPUGraphicsPipelineCreateInfo info{};
    info.vertex_shader = vs;
    info.fragment_shader = fs;
    info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    info.target_info.color_target_descriptions = &target;
    info.target_info.num_color_targets = 1;
    info.target_info.depth_stencil_format = SDL_GPU_TEXTUREFORMAT_INVALID;
    SDL_GPUGraphicsPipeline* pipe = SDL_CreateGPUGraphicsPipeline(dev, &info);
    if (pipe == nullptr)
    {
        core::Log::Error("psyz", "SDL_CreateGPUGraphicsPipeline (present): {}", SDL_GetError());
        return {};
    }
    return {dev, pipe};
}

bool CreatePipelines()
{
    const GpuShaderHandle psx_vs =
        CreateSpvShader({psx::kPsxVertSpv, psx::kPsxVertSpvLen, SDL_GPU_SHADERSTAGE_VERTEX, 0, 1});
    const GpuShaderHandle psx_fs = CreateSpvShader(
        {psx::kPsxFragSpv, psx::kPsxFragSpvLen, SDL_GPU_SHADERSTAGE_FRAGMENT, 2, 1});
    const GpuShaderHandle clr_vs = CreateSpvShader(
        {psx::kClearVertSpv, psx::kClearVertSpvLen, SDL_GPU_SHADERSTAGE_VERTEX, 0, 1});
    const GpuShaderHandle clr_fs = CreateSpvShader(
        {psx::kClearFragSpv, psx::kClearFragSpvLen, SDL_GPU_SHADERSTAGE_FRAGMENT, 0, 0});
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
    if (dev == nullptr || !ActiveGpu().swapchain_ok || ActiveGpu().window == nullptr)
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
    ActiveGpu().clear_pipe.Reset();
    ActiveGpu().present_pipe.Reset();
    ActiveGpu().present_pipe_format = SDL_GPU_TEXTUREFORMAT_INVALID;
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
    ActiveGpu().rgb24_shadow.clear();
    ActiveGpu().rgb24_shadow_valid = false;
}

bool CreateDeviceAndSwapchain(SDL_Window* window, bool headless)
{
    const char* debug_env = std::getenv("BOF3_GPU_DEBUG");
    const bool debug_mode = debug_env != nullptr && debug_env[0] == '1';
    ActiveGpu().device.reset(SDL_CreateGPUDevice(SDL_GPU_SHADERFORMAT_SPIRV, debug_mode, "vulkan"));
    if (!ActiveGpu().device)
    {
        core::Log::Error("psyz", "SDL_CreateGPUDevice: {}", SDL_GetError());
        return false;
    }
    core::Log::Info("psyz", "SDL_GPU with driver {}",
                    SDL_GetGPUDeviceDriver(ActiveGpu().device.get()));

    ActiveGpu().headless_mode = headless;
    ActiveGpu().window = headless ? nullptr : window;
    if (ActiveGpu().window == nullptr)
    {
        ActiveGpu().swapchain_ok = false;
        return true;
    }

    ActiveGpu().swapchain_ok =
        SDL_ClaimWindowForGPUDevice(ActiveGpu().device.get(), ActiveGpu().window);
    if (!ActiveGpu().swapchain_ok)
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

void SubmitCmd()
{
    if (ActiveGpu().cmd != nullptr)
    {
        SDL_SubmitGPUCommandBuffer(ActiveGpu().cmd);
        ActiveGpu().cmd = nullptr;
        ActiveGpu().upload_used = 0;
        ActiveGpu().upload_needs_cycle = true;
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
    ActiveGpu().cmd = nullptr;
    ActiveGpu().upload_used = 0;
    ActiveGpu().upload_needs_cycle = true;
    if (fence)
    {
        SDL_GPUFence* raw = fence.Get();
        SDL_WaitForGPUFences(dev, true, &raw, 1);
    }
}

void SubmitFrame()
{
    if (ActiveGpu().cmd == nullptr)
    {
        return;
    }
    if (ActiveGpu().swapchain_ok)
    {
        SubmitCmd();
        return;
    }
    SDL_GPUDevice* dev = ActiveGpu().device.get();
    GpuFenceHandle& fence = ActiveGpu().frame_fences[ActiveGpu().frame_fence_idx];
    if (fence)
    {
        SDL_GPUFence* raw = fence.Get();
        SDL_WaitForGPUFences(dev, true, &raw, 1);
        fence.Reset();
    }
    fence.Reset(dev, SDL_SubmitGPUCommandBufferAndAcquireFence(ActiveGpu().cmd));
    ActiveGpu().cmd = nullptr;
    ActiveGpu().upload_used = 0;
    ActiveGpu().upload_needs_cycle = true;
    ActiveGpu().frame_fence_idx = (ActiveGpu().frame_fence_idx + 1) % kMaxFramesInFlight;
}

SDL_GPUGraphicsPipeline* EnsurePresentPipeline(SDL_GPUTextureFormat format)
{
    if (!ActiveGpu().device || format == SDL_GPU_TEXTUREFORMAT_INVALID)
    {
        return nullptr;
    }
    if (ActiveGpu().present_pipe && ActiveGpu().present_pipe_format == format)
    {
        return ActiveGpu().present_pipe.Get();
    }
    const GpuShaderHandle vs = CreateSpvShader(
        {psx::kPresentVertSpv, psx::kPresentVertSpvLen, SDL_GPU_SHADERSTAGE_VERTEX, 0, 0});
    const GpuShaderHandle fs = CreateSpvShader(
        {psx::kPresentFragSpv, psx::kPresentFragSpvLen, SDL_GPU_SHADERSTAGE_FRAGMENT, 1, 1});
    if (!vs || !fs)
    {
        return nullptr;
    }
    ActiveGpu().present_pipe = CreatePresentPipeline(vs.Get(), fs.Get(), format);
    ActiveGpu().present_pipe_format =
        ActiveGpu().present_pipe ? format : SDL_GPU_TEXTUREFORMAT_INVALID;
    return ActiveGpu().present_pipe.Get();
}

void ConfigureVSync(double target_fps)
{
    if (ActiveGpu().vsync_mode == PSYZ_VSYNC_ON)
    {
        ActiveGpu().use_driver_vsync = SetDriverVsync(true, false);
        return;
    }
    if (ActiveGpu().vsync_mode == PSYZ_VSYNC_OFF || ActiveGpu().vsync_mode == PSYZ_VSYNC_LIMITLESS)
    {
        SetDriverVsync(false, true);
        ActiveGpu().use_driver_vsync = false;
        return;
    }
    SDL_DisplayID display_id =
        ActiveGpu().window != nullptr ? SDL_GetDisplayForWindow(ActiveGpu().window) : 0;
    if (display_id == 0)
    {
        display_id = SDL_GetPrimaryDisplay();
    }
    const SDL_DisplayMode* mode = SDL_GetCurrentDisplayMode(display_id);
    const double detected =
        (mode != nullptr && mode->refresh_rate > 0.0F) ? mode->refresh_rate : kDefaultMonitorHz;
    const double target_time = 1.0 / target_fps;
    const bool match =
        std::fabs((1.0 / detected) - target_time) < (target_time * kRefreshTolerance);
    if (match && SetDriverVsync(true, false))
    {
        ActiveGpu().use_driver_vsync = true;
        core::Log::Info("psyz", "detected {:.2f} Hz monitor, use driver VSync", detected);
    }
    else
    {
        SetDriverVsync(false, false);
        ActiveGpu().use_driver_vsync = false;
        core::Log::Info("psyz",
                        "detected {:.2f} Hz monitor but targeting {:.2f}, use frame limiter",
                        detected, target_fps);
    }
}

void UpdateTargetFramerate(double fps)
{
    ActiveGpu().target_fps = fps;
    ActiveGpu().target_frame_us = kMicrosPerSecond / fps;
    ActiveGpu().last_frame_time = SDL_GetPerformanceCounter();
    ActiveGpu().frame_deadline = ActiveGpu().last_frame_time;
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
    if (ActiveGpu().overlay_init_cb != nullptr && ActiveGpu().window != nullptr)
    {
        ActiveGpu().overlay_init_cb(ActiveGpu().window, ActiveGpu().device.get());
    }
    return true;
}

void ShutdownGpuDevice()
{
    if (ActiveGpu().overlay_destroy_cb != nullptr)
    {
        ActiveGpu().overlay_destroy_cb();
    }
    if (ActiveGpu().device)
    {
        ReleaseGpuResources();
        if (ActiveGpu().swapchain_ok && ActiveGpu().window != nullptr)
        {
            SDL_ReleaseWindowFromGPUDevice(ActiveGpu().device.get(), ActiveGpu().window);
            ActiveGpu().swapchain_ok = false;
        }
        ActiveGpu().device.reset();
    }
    ActiveGpu().window = nullptr;
    ActiveGpu().initialized = false;
    ActiveGpu().init_ok = false;
    ActiveGpu().swapchain_acquire_warned = false;
    ActiveGpu().applied_present_mode = -1;
}

void ResetGpuState()
{
    ActiveGpu().cur_tpage = 0;
    ActiveGpu().internal_res = 1U;
    ActiveGpu().pending_internal_res = 1U;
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

void PaceOneVBlank()
{
    if (ActiveGpu().perf_freq == 0)
    {
        return;
    }
    const double target_us = ActiveGpu().target_frame_us;
    if (!ActiveGpu().use_driver_vsync && ActiveGpu().vsync_mode != PSYZ_VSYNC_LIMITLESS)
    {
        const std::uint64_t now = SDL_GetPerformanceCounter();
        const auto period = static_cast<std::uint64_t>(
            target_us * static_cast<double>(ActiveGpu().perf_freq) / kMicrosPerSecond);
        const VBlankPaceResult pace =
            AdvanceVBlankDeadline(now, ActiveGpu().frame_deadline, period);
        ActiveGpu().frame_deadline = pace.next_deadline;
        if (pace.sleep_ticks > 0)
        {
            SDL_DelayPrecise(SDL_NS_PER_SECOND * pace.sleep_ticks / ActiveGpu().perf_freq);
        }
    }
    const std::uint64_t end = SDL_GetPerformanceCounter();
    const auto to_us = [](std::uint64_t a, std::uint64_t b)
    {
        return static_cast<double>(b - a) * kMicrosPerSecond /
               static_cast<double>(ActiveGpu().perf_freq);
    };
    ActiveGpu().stats.last_frame_time_us = to_us(ActiveGpu().last_frame_time, end);
    ActiveGpu().stats.last_draw_time_us =
        to_us(ActiveGpu().last_frame_time, ActiveGpu().finish_time);
    ActiveGpu().stats.target_frame_time_us = target_us;
    ++ActiveGpu().stats.total_frames;
    ActiveGpu().stats.using_driver_vsync = ActiveGpu().use_driver_vsync;
    ActiveGpu().last_frame_time = end;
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
constexpr int kAspectFillMode = 2;
constexpr int kDitherOffMode = 1;
constexpr int kDitherOnMode = 2;
constexpr int kVsyncOffMode = 1;
constexpr int kVsyncOnMode = 2;
constexpr int kVsyncLimitlessMode = 3;
}

using namespace gpu_detail;

OverlayGpuInitFn SetOverlayGpuInitCallback(OverlayGpuInitFn callback)
{
    return Psyz_OverlayInit_SDL3GPU(callback);
}

OverlayGpuPrepareFn SetOverlayGpuPrepareCallback(OverlayGpuPrepareFn callback)
{
    const OverlayGpuPrepareFn prev = ActiveGpu().overlay_prepare_cb;
    ActiveGpu().overlay_prepare_cb = callback;
    return prev;
}

OverlayGpuRenderFn SetOverlayGpuRenderCallback(OverlayGpuRenderFn callback)
{
    return Psyz_OverlayRender_SDL3GPU(callback);
}

OverlayFrameFn SetOverlayFrameCallback(OverlayFrameFn callback)
{
    return Psyz_OverlayFrameCB(callback);
}

OverlayDestroyFn SetOverlayDestroyCallback(OverlayDestroyFn callback)
{
    return Psyz_OverlayDestroyCB(callback);
}

void PresentVBlank()
{
    Psyz_VideoVSync(0);
}

void SetInternalResolution(std::uint32_t scale)
{
    Psyz_VideoSetInternalResolution(scale);
}

std::uint32_t GetInternalResolution()
{
    return Psyz_VideoGetInternalResolution();
}

void SetAspectMode(int mode)
{
    ActiveGpu().aspect_fill = (mode == kAspectFillMode);
    ActiveGpu().aspect_mode = (mode == 1) ? PSYZ_ASPECT_SQUARE : PSYZ_ASPECT_DISPLAY;
}

void SetPresentLinearFilter(bool linear)
{
    ActiveGpu().present_linear = linear;
}

void SetPresentShader(int preset)
{
    ActiveGpu().present_shader = std::clamp(preset, 0, kPresentShaderMax);
}

void SetDitherMode(int mode)
{
    const bool next_force = (mode == kDitherOnMode);
    const PsyzDitherMode next_mode = (mode == kDitherOffMode) ? PSYZ_DITHER_OFF : PSYZ_DITHER_AUTO;
    if (next_force == ActiveGpu().dither_force_on && next_mode == ActiveGpu().dither_mode)
    {
        return;
    }
    Draw_FlushBuffer();
    ActiveGpu().dither_force_on = next_force;
    ActiveGpu().dither_mode = next_mode;
}

void SetColor24Bit(bool enabled)
{
    if (ActiveGpu().color_24bit == enabled)
    {
        return;
    }
    Draw_FlushBuffer();
    ActiveGpu().color_24bit = enabled;
}

void SetTexture3DFilter(int mode)
{
    constexpr int kMaxTex3dFilter = 2;
    const int clamped = std::clamp(mode, 0, kMaxTex3dFilter);
    if (ActiveGpu().tex_3d_filter == clamped)
    {
        return;
    }
    Draw_FlushBuffer();
    ActiveGpu().tex_3d_filter = clamped;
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
        .disp_w = ActiveGpu().disp_w,
        .disp_h = ActiveGpu().disp_h,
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
        Psyz_VideoSetVsyncMode(PSYZ_VSYNC_OFF);
    }
    else if (mode == kVsyncOnMode)
    {
        Psyz_VideoSetVsyncMode(PSYZ_VSYNC_ON);
    }
    else if (mode == kVsyncLimitlessMode)
    {
        Psyz_VideoSetVsyncMode(PSYZ_VSYNC_LIMITLESS);
    }
    else
    {
        Psyz_VideoSetVsyncMode(PSYZ_VSYNC_AUTO);
    }
}

void SetDebugShowVram(bool show)
{
    ActiveGpu().debug_show_vram = show;
}

namespace
{

std::uint64_t ComputeGpuMemoryBytes() noexcept
{
    constexpr std::uint64_t kRgbaBytes = 4ULL;
    const auto tex_bytes = [](unsigned w, unsigned h) -> std::uint64_t
    { return static_cast<std::uint64_t>(w) * static_cast<std::uint64_t>(h) * kRgbaBytes; };
    const auto& gpu = ActiveGpu();
    std::uint64_t bytes = kCanonicalVramBytes;
    if (gpu.vram_1x)
    {
        bytes += tex_bytes(kVramWidth, kVramHeight);
    }
    if (gpu.vram_sample)
    {
        bytes += tex_bytes(kVramWidth, kVramHeight);
    }
    if (gpu.display_nx)
    {
        bytes += tex_bytes(kVramWidth * gpu.internal_res, kVramHeight * gpu.internal_res);
    }
    if (gpu.dst_nx)
    {
        bytes += tex_bytes(kVramWidth * gpu.internal_res, kVramHeight * gpu.internal_res);
    }
    if (gpu.present_tex)
    {
        bytes += tex_bytes(gpu.present_tex_w, gpu.present_tex_h);
    }
    if (gpu.rgb24_tex)
    {
        bytes += tex_bytes(gpu.rgb24_tex_w, gpu.rgb24_tex_h);
    }
    if (gpu.composite_tex)
    {
        bytes += tex_bytes(gpu.composite_tex_w, gpu.composite_tex_h);
    }
    if (gpu.vbuf)
    {
        bytes += (kMaxVertices * sizeof(GpuVertex)) + (kMaxIndices * sizeof(std::uint16_t));
    }
    if (gpu.upload_transfer)
    {
        bytes += kVramBytes;
    }
    if (gpu.download_transfer)
    {
        bytes += kVramBytes;
    }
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
    out.driver_vsync = gpu.stats.using_driver_vsync;
    return out;
}

void ResetGpuForSoftReset()
{
    Draw_Reset();
    ActiveGpu().disp_on = false;
    ActiveGpu().display_rgb24 = false;
    ActiveGpu().rgb24_dirty = true;
    ActiveGpu().rgb24_shadow_valid = false;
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
        if (ActiveGpu().internal_res > 1U && ActiveGpu().display_nx)
        {
            FillTargetRect(ActiveGpu().display_nx.Get(), kVramWidth * ActiveGpu().internal_res,
                           kVramHeight * ActiveGpu().internal_res,
                           ScaleRect(full, ActiveGpu().internal_res), 0, 0, 0);
        }
    }
}

}

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    using namespace psx::gpu_detail;

    int Psyz_VideoVSync(int mode)
    {
        if (psx::ConsumeHostTimingReset())
        {
            ActiveGpu().last_frame_time = SDL_GetPerformanceCounter();
            ActiveGpu().frame_deadline = ActiveGpu().last_frame_time;
            ActiveGpu().finish_time = ActiveGpu().last_frame_time;
            if (ActiveGpu().init_ok)
            {
                ConfigureVSync(ActiveGpu().target_fps);
            }
        }
        if (mode == 0 || mode > 1)
        {
            PresentFrame();
            PaceOneVBlank();
        }
        return 0;
    }

    unsigned Psyz_VideoGetInternalResolution(void)
    {
        return ActiveGpu().internal_res;
    }

    int Psyz_VideoSetInternalResolution(unsigned multiplier)
    {
        if (multiplier > PSYZ_INTERNAL_RES_MAX)
        {
            return -1;
        }
        ActiveGpu().pending_internal_res = multiplier;
        return 0;
    }

    int Psyz_VideoSetAspectMode(PsyzAspectMode mode)
    {
        if (mode != PSYZ_ASPECT_DISPLAY && mode != PSYZ_ASPECT_SQUARE)
        {
            return -1;
        }
        ActiveGpu().aspect_mode = mode;
        return 0;
    }

    PsyzAspectMode Psyz_VideoGetAspectMode(void)
    {
        return ActiveGpu().aspect_mode;
    }

    PsyzSize Psyz_VideoGetDisplaySize(void)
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

    int Psyz_VideoSimulateDisplay(PsyzSize size)
    {
        if (size.w < 0 || size.h < 0 || (size.w == 0) != (size.h == 0))
        {
            return -1;
        }
        ActiveGpu().simulated_display = size;
        return 0;
    }

    int Psyz_VideoSetResolution(PsyzSize size)
    {
        ActiveGpu().res_request = size;
        return 0;
    }

    int Psyz_VideoSetAnchor(PsyzAnchor anchor)
    {
        ActiveGpu().anchor = anchor;
        return 0;
    }

    PsyzAnchor Psyz_VideoGetAnchor(void)
    {
        return ActiveGpu().anchor;
    }

    PsyzRect Psyz_VideoGetDrawArea(void)
    {
        return {0, 0, ActiveGpu().disp_w, ActiveGpu().disp_h};
    }

    int Psyz_VideoSetVsyncMode(PsyzVsyncMode mode)
    {
        if (mode == ActiveGpu().pending_vsync_mode && !ActiveGpu().vsync_dirty)
        {
            return 0;
        }
        ActiveGpu().pending_vsync_mode = mode;
        ActiveGpu().vsync_dirty = true;
        return 0;
    }

    PsyzVsyncMode Psyz_VideoGetVsyncMode(void)
    {
        return ActiveGpu().pending_vsync_mode;
    }

    int Psyz_VideoSetDitheringMode(PsyzDitherMode mode)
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

    PsyzDitherMode Psyz_VideoGetDitheringMode(void)
    {
        return ActiveGpu().dither_mode;
    }

    int Psyz_VideoStats(PsyzVideoStats* stats)
    {
        if (stats == nullptr || !ActiveGpu().init_ok)
        {
            return -1;
        }
        *stats = ActiveGpu().stats;
        return 0;
    }

    PsyzOverlayInitCB_SDL3GPU Psyz_OverlayInit_SDL3GPU(PsyzOverlayInitCB_SDL3GPU cb)
    {
        PsyzOverlayInitCB_SDL3GPU prev = ActiveGpu().overlay_init_cb;
        ActiveGpu().overlay_init_cb = cb;
        if (cb != nullptr && ActiveGpu().device && ActiveGpu().window != nullptr)
        {
            cb(ActiveGpu().window, ActiveGpu().device.get());
        }
        return prev;
    }

    PsyzOverlayRenderCB_SDL3GPU Psyz_OverlayRender_SDL3GPU(PsyzOverlayRenderCB_SDL3GPU cb)
    {
        PsyzOverlayRenderCB_SDL3GPU prev = ActiveGpu().overlay_render_cb;
        ActiveGpu().overlay_render_cb = cb;
        return prev;
    }

    PsyzOverlayFrameCB Psyz_OverlayFrameCB(PsyzOverlayFrameCB cb)
    {
        PsyzOverlayFrameCB prev = ActiveGpu().overlay_frame_cb;
        ActiveGpu().overlay_frame_cb = cb;
        return prev;
    }

    PsyzOverlayDestroyCB Psyz_OverlayDestroyCB(PsyzOverlayDestroyCB cb)
    {
        PsyzOverlayDestroyCB prev = ActiveGpu().overlay_destroy_cb;
        ActiveGpu().overlay_destroy_cb = cb;
        return prev;
    }
}
// NOLINTEND(readability-identifier-naming)
