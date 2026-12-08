#include "psx/backend.h"
#include "psx/shaders/psx_hlsl.h"
#include "psx/shaders/psx_msl.h"
#include "psx/shaders/psx_spv.h"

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

#ifdef __linux__
#include <linux/prctl.h>
#include <sys/prctl.h>
#endif

namespace psx
{
namespace gpu_detail
{
namespace
{
GpuContext s_active_gpu;

#ifdef _WIN32
struct D3dBlobVtbl
{
    std::int32_t(__stdcall* query_interface)(void*, const void*, void**);
    std::uint32_t(__stdcall* add_ref)(void*);
    std::uint32_t(__stdcall* release)(void*);
    void*(__stdcall* get_buffer_pointer)(void*);
    std::size_t(__stdcall* get_buffer_size)(void*);
};

struct D3dBlob
{
    D3dBlobVtbl* vtbl;
};

using D3dCompileFn = std::int32_t(__stdcall*)(const void*, std::size_t, const char*, const void*,
                                              void*, const char*, const char*, std::uint32_t,
                                              std::uint32_t, D3dBlob**, D3dBlob**);

bool CompileHlslDxbc(const char* source, const char* profile, std::vector<std::uint8_t>& out)
{
    if (ActiveGpu().d3d_compiler == nullptr)
    {
        ActiveGpu().d3d_compiler = SDL_LoadObject("d3dcompiler_47.dll");
    }
    SDL_SharedObject* d3d = ActiveGpu().d3d_compiler;
    if (d3d == nullptr)
    {
        core::Log::Error("psyz", "cannot load d3dcompiler_47.dll for D3D12 shaders");
        return false;
    }
    const SDL_FunctionPointer raw_proc = SDL_LoadFunction(d3d, "D3DCompile");
    D3dCompileFn compile = nullptr;
    std::memcpy(&compile, &raw_proc, sizeof(compile));
    if (compile == nullptr)
    {
        return false;
    }
    D3dBlob* code = nullptr;
    D3dBlob* errors = nullptr;
    const std::int32_t hr = compile(source, std::strlen(source), nullptr, nullptr, nullptr, "main",
                                    profile, 0, 0, &code, &errors);
    if (errors != nullptr)
    {
        if (hr < 0)
        {
            core::Log::Error("psyz", "HLSL compile failed: {}",
                             static_cast<const char*>(errors->vtbl->get_buffer_pointer(errors)));
        }
        errors->vtbl->release(errors);
    }
    if (hr < 0 || code == nullptr)
    {
        return false;
    }
    const auto* ptr = static_cast<const std::uint8_t*>(code->vtbl->get_buffer_pointer(code));
    const std::size_t len = code->vtbl->get_buffer_size(code);
    out.assign(ptr, ptr + len);
    code->vtbl->release(code);
    return true;
}
#endif

struct ShaderSourceBundle
{
    const std::uint8_t* spv = nullptr;
    std::size_t spv_len = 0;
    const char* hlsl = nullptr;
    const char* hlsl_profile = nullptr;
    const char* msl = nullptr;
    SDL_GPUShaderStage stage = SDL_GPU_SHADERSTAGE_VERTEX;
    std::uint32_t samplers = 0;
    std::uint32_t uniform_buffers = 0;
};

SDL_GPUShader* CreateShaderFromBundle(const ShaderSourceBundle& bundle)
{
    const SDL_GPUShaderFormat formats = SDL_GetGPUShaderFormats(ActiveGpu().device);
    SDL_GPUShaderCreateInfo info{};
    info.stage = bundle.stage;
    info.num_samplers = bundle.samplers;
    info.num_uniform_buffers = bundle.uniform_buffers;
    std::vector<std::uint8_t> dxbc;
    if ((formats & SDL_GPU_SHADERFORMAT_SPIRV) != 0)
    {
        info.format = SDL_GPU_SHADERFORMAT_SPIRV;
        info.code = bundle.spv;
        info.code_size = bundle.spv_len;
        info.entrypoint = "main";
    }
#ifdef _WIN32
    else if ((formats & SDL_GPU_SHADERFORMAT_DXBC) != 0)
    {
        if (!CompileHlslDxbc(bundle.hlsl, bundle.hlsl_profile, dxbc))
        {
            return nullptr;
        }
        info.format = SDL_GPU_SHADERFORMAT_DXBC;
        info.code = dxbc.data();
        info.code_size = dxbc.size();
        info.entrypoint = "main";
    }
#endif
    else if ((formats & SDL_GPU_SHADERFORMAT_MSL) != 0)
    {
        info.format = SDL_GPU_SHADERFORMAT_MSL;
        info.code = reinterpret_cast<const std::uint8_t*>(bundle.msl);
        info.code_size = std::strlen(bundle.msl);
        info.entrypoint = "main0";
    }
    else
    {
        core::Log::Error("psyz", "no supported SDL_GPU shader format available");
        return nullptr;
    }
    SDL_GPUShader* shader = SDL_CreateGPUShader(ActiveGpu().device, &info);
    if (shader == nullptr)
    {
        core::Log::Error("psyz", "SDL_CreateGPUShader: {}", SDL_GetError());
    }
    return shader;
}

SDL_GPUGraphicsPipeline* CreatePsxPipeline(SDL_GPUShader* vs, SDL_GPUShader* fs)
{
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
    SDL_GPUGraphicsPipeline* pipe = SDL_CreateGPUGraphicsPipeline(ActiveGpu().device, &info);
    if (pipe == nullptr)
    {
        core::Log::Error("psyz", "SDL_CreateGPUGraphicsPipeline: {}", SDL_GetError());
    }
    return pipe;
}

SDL_GPUGraphicsPipeline* CreateClearPipeline(SDL_GPUShader* vs, SDL_GPUShader* fs)
{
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
    SDL_GPUGraphicsPipeline* pipe = SDL_CreateGPUGraphicsPipeline(ActiveGpu().device, &info);
    if (pipe == nullptr)
    {
        core::Log::Error("psyz", "SDL_CreateGPUGraphicsPipeline (clear): {}", SDL_GetError());
    }
    return pipe;
}

bool CreatePipelines()
{
    SDL_GPUShader* psx_vs =
        CreateShaderFromBundle({psx::kPsxVertSpv, psx::kPsxVertSpvLen, psx::kPsxVertHlsl, "vs_5_1",
                                psx::kPsxVertMsl, SDL_GPU_SHADERSTAGE_VERTEX, 0, 1});
    SDL_GPUShader* psx_fs =
        CreateShaderFromBundle({psx::kPsxFragSpv, psx::kPsxFragSpvLen, psx::kPsxFragHlsl, "ps_5_1",
                                psx::kPsxFragMsl, SDL_GPU_SHADERSTAGE_FRAGMENT, 2, 1});
    SDL_GPUShader* clr_vs =
        CreateShaderFromBundle({psx::kClearVertSpv, psx::kClearVertSpvLen, psx::kClearVertHlsl,
                                "vs_5_1", psx::kClearVertMsl, SDL_GPU_SHADERSTAGE_VERTEX, 0, 1});
    SDL_GPUShader* clr_fs =
        CreateShaderFromBundle({psx::kClearFragSpv, psx::kClearFragSpvLen, psx::kClearFragHlsl,
                                "ps_5_1", psx::kClearFragMsl, SDL_GPU_SHADERSTAGE_FRAGMENT, 0, 0});
    if (psx_vs != nullptr && psx_fs != nullptr && clr_vs != nullptr && clr_fs != nullptr)
    {
        ActiveGpu().psx_pipe = CreatePsxPipeline(psx_vs, psx_fs);
        ActiveGpu().clear_pipe = CreateClearPipeline(clr_vs, clr_fs);
    }
    if (psx_vs != nullptr)
    {
        SDL_ReleaseGPUShader(ActiveGpu().device, psx_vs);
    }
    if (psx_fs != nullptr)
    {
        SDL_ReleaseGPUShader(ActiveGpu().device, psx_fs);
    }
    if (clr_vs != nullptr)
    {
        SDL_ReleaseGPUShader(ActiveGpu().device, clr_vs);
    }
    if (clr_fs != nullptr)
    {
        SDL_ReleaseGPUShader(ActiveGpu().device, clr_fs);
    }
    return ActiveGpu().psx_pipe != nullptr && ActiveGpu().clear_pipe != nullptr;
}

bool SetDriverVsync(bool enable)
{
    if (ActiveGpu().device == nullptr || !ActiveGpu().swapchain_ok || ActiveGpu().window == nullptr)
    {
        return false;
    }
    SDL_GPUPresentMode mode = SDL_GPU_PRESENTMODE_VSYNC;
    if (!enable)
    {
        if (SDL_WindowSupportsGPUPresentMode(ActiveGpu().device, ActiveGpu().window,
                                             SDL_GPU_PRESENTMODE_IMMEDIATE))
        {
            mode = SDL_GPU_PRESENTMODE_IMMEDIATE;
        }
        else if (SDL_WindowSupportsGPUPresentMode(ActiveGpu().device, ActiveGpu().window,
                                                  SDL_GPU_PRESENTMODE_MAILBOX))
        {
            mode = SDL_GPU_PRESENTMODE_MAILBOX;
        }
    }
    if (static_cast<int>(mode) == ActiveGpu().applied_present_mode)
    {
        return enable;
    }
    if (!SDL_SetGPUSwapchainParameters(ActiveGpu().device, ActiveGpu().window,
                                       SDL_GPU_SWAPCHAINCOMPOSITION_SDR, mode))
    {
        return false;
    }
    ActiveGpu().applied_present_mode = static_cast<int>(mode);
    return enable;
}

bool SDLCALL OnAppEvent([[maybe_unused]] void* userdata, SDL_Event* event)
{
    if (event->type == SDL_EVENT_TERMINATING)
    {
        SDL_SetAtomicInt(&ActiveGpu().quit_requested, 1);
        Psyz_AudioPause();
    }
    else if (event->type == SDL_EVENT_WILL_ENTER_BACKGROUND ||
             event->type == SDL_EVENT_DID_ENTER_BACKGROUND)
    {
        if (SDL_GetAtomicInt(&ActiveGpu().in_background) == 0)
        {
            SDL_SetAtomicInt(&ActiveGpu().resume_audio, Psyz_AudioIsPaused() != 0 ? 0 : 1);
        }
        SDL_SetAtomicInt(&ActiveGpu().in_background, 1);
        Psyz_AudioPause();
    }
    else if (event->type == SDL_EVENT_DID_ENTER_FOREGROUND)
    {
        SDL_SetAtomicInt(&ActiveGpu().in_background, 0);
        SDL_SetAtomicInt(&ActiveGpu().timing_reset, 1);
        if (SDL_SetAtomicInt(&ActiveGpu().resume_audio, 0) != 0)
        {
            Psyz_AudioUnpause();
        }
    }
    return true;
}

template <typename T, typename ReleaseFn> void ReleaseHandle(T*& handle, ReleaseFn release)
{
    if (handle != nullptr)
    {
        release(ActiveGpu().device, handle);
        handle = nullptr;
    }
}

void ReleaseGpuResources()
{
    SDL_WaitForGPUIdle(ActiveGpu().device);
    for (SDL_GPUFence*& fence : ActiveGpu().frame_fences)
    {
        ReleaseHandle(fence, SDL_ReleaseGPUFence);
    }
    ReleaseHandle(ActiveGpu().readback_fence, SDL_ReleaseGPUFence);
    ActiveGpu().readback_count = 0;
    ActiveGpu().readback_used = 0;
    ReleaseHandle(ActiveGpu().psx_pipe, SDL_ReleaseGPUGraphicsPipeline);
    ReleaseHandle(ActiveGpu().clear_pipe, SDL_ReleaseGPUGraphicsPipeline);
    ReleaseHandle(ActiveGpu().present_tex, SDL_ReleaseGPUTexture);
    ActiveGpu().present_tex_w = 0;
    ActiveGpu().present_tex_h = 0;
    ReleaseHandle(ActiveGpu().rgb24_tex, SDL_ReleaseGPUTexture);
    ActiveGpu().rgb24_tex_w = 0;
    ActiveGpu().rgb24_tex_h = 0;
    ReleaseHandle(ActiveGpu().vram_1x, SDL_ReleaseGPUTexture);
    ReleaseHandle(ActiveGpu().vram_sample, SDL_ReleaseGPUTexture);
    ReleaseScaledTargets();
    ReleaseHandle(ActiveGpu().sampler, SDL_ReleaseGPUSampler);
    ReleaseHandle(ActiveGpu().vbuf, SDL_ReleaseGPUBuffer);
    ReleaseHandle(ActiveGpu().ibuf, SDL_ReleaseGPUBuffer);
    ReleaseHandle(ActiveGpu().clear_vbuf, SDL_ReleaseGPUBuffer);
    ReleaseHandle(ActiveGpu().vtx_transfer, SDL_ReleaseGPUTransferBuffer);
    ReleaseHandle(ActiveGpu().upload_transfer, SDL_ReleaseGPUTransferBuffer);
    ReleaseHandle(ActiveGpu().download_transfer, SDL_ReleaseGPUTransferBuffer);
    ActiveGpu().upload_used = 0;
    ActiveGpu().upload_needs_cycle = true;
    ActiveGpu().rgb24_shadow.clear();
    ActiveGpu().rgb24_shadow_valid = false;
}

bool CreateDeviceAndWindow()
{
    if (!SDL_Init(SDL_INIT_VIDEO))
    {
        core::Log::Error("psyz", "SDL_Init: {}", SDL_GetError());
        return false;
    }
    const SDL_GPUShaderFormat formats =
#if defined(_WIN32)
        SDL_GPU_SHADERFORMAT_SPIRV | SDL_GPU_SHADERFORMAT_DXBC;
#elif defined(__APPLE__)
        SDL_GPU_SHADERFORMAT_MSL;
#else
        SDL_GPU_SHADERFORMAT_SPIRV;
#endif
    const char* debug_env = std::getenv("BOF3_GPU_DEBUG");
    const bool debug_mode = debug_env != nullptr && debug_env[0] == '1';
    ActiveGpu().device = SDL_CreateGPUDevice(formats, debug_mode, nullptr);
    if (ActiveGpu().device == nullptr)
    {
        core::Log::Error("psyz", "SDL_CreateGPUDevice: {}", SDL_GetError());
        return false;
    }
    core::Log::Info("psyz", "SDL_GPU with driver {}", SDL_GetGPUDeviceDriver(ActiveGpu().device));

    if (ActiveGpu().headless_mode)
    {
        ActiveGpu().window = nullptr;
        ActiveGpu().swapchain_ok = false;
        ActiveGpu().window_visible = false;
        return true;
    }

    ActiveGpu().window =
        SDL_CreateWindow(ActiveGpu().title.data(), kDefaultWindowWidth, kDefaultWindowHeight,
                         SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
    if (ActiveGpu().window == nullptr)
    {
        core::Log::Error("psyz", "SDL_CreateWindow: {}", SDL_GetError());
        return false;
    }
    SDL_SyncWindow(ActiveGpu().window);
    ActiveGpu().swapchain_ok = SDL_ClaimWindowForGPUDevice(ActiveGpu().device, ActiveGpu().window);
    if (!ActiveGpu().swapchain_ok)
    {
        core::Log::Warn("psyz", "no swapchain, presentation disabled: {}", SDL_GetError());
    }
    ActiveGpu().window_visible = true;
    return true;
}

void HandleSdlEvent(const SDL_Event& event)
{
    switch (event.type)
    {
    case SDL_EVENT_QUIT:
        SDL_SetAtomicInt(&ActiveGpu().quit_requested, 1);
        break;
    case SDL_EVENT_WINDOW_RESIZED:
    case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
        if (ActiveGpu().window != nullptr)
        {
            SDL_GetWindowSizeInPixels(ActiveGpu().window, &ActiveGpu().win_w, &ActiveGpu().win_h);
        }
        break;
    case SDL_EVENT_WINDOW_DISPLAY_CHANGED:
    case SDL_EVENT_DISPLAY_CURRENT_MODE_CHANGED:
        if (ActiveGpu().init_ok)
        {
            ActiveGpu().vsync_dirty = true;
        }
        break;
    case SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED:
        SetWindowSizeInPixels(ActiveGpu().win_w, ActiveGpu().win_h);
        break;
    case SDL_EVENT_KEY_DOWN:
        if (event.key.scancode == SDL_SCANCODE_F6 && !event.key.repeat)
        {
            ActiveGpu().debug_show_vram = !ActiveGpu().debug_show_vram;
        }
        break;
    default:
        break;
    }
}

}

GpuContext& ActiveGpu()
{
    return s_active_gpu;
}

SDL_GPUCommandBuffer* AcquireCmd()
{
    if (ActiveGpu().cmd == nullptr && ActiveGpu().device != nullptr)
    {
        ActiveGpu().cmd = SDL_AcquireGPUCommandBuffer(ActiveGpu().device);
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
    SDL_GPUFence* fence = SDL_SubmitGPUCommandBufferAndAcquireFence(ActiveGpu().cmd);
    ActiveGpu().cmd = nullptr;
    ActiveGpu().upload_used = 0;
    ActiveGpu().upload_needs_cycle = true;
    if (fence != nullptr)
    {
        SDL_WaitForGPUFences(ActiveGpu().device, true, &fence, 1);
        SDL_ReleaseGPUFence(ActiveGpu().device, fence);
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
    SDL_GPUFence*& fence = ActiveGpu().frame_fences[ActiveGpu().frame_fence_idx];
    if (fence != nullptr)
    {
        SDL_WaitForGPUFences(ActiveGpu().device, true, &fence, 1);
        SDL_ReleaseGPUFence(ActiveGpu().device, fence);
    }
    fence = SDL_SubmitGPUCommandBufferAndAcquireFence(ActiveGpu().cmd);
    ActiveGpu().cmd = nullptr;
    ActiveGpu().upload_used = 0;
    ActiveGpu().upload_needs_cycle = true;
    ActiveGpu().frame_fence_idx = (ActiveGpu().frame_fence_idx + 1) % kMaxFramesInFlight;
}

void ConfigureVSync(double target_fps)
{
    if (ActiveGpu().vsync_mode == PSYZ_VSYNC_ON)
    {
        ActiveGpu().use_driver_vsync = SetDriverVsync(true);
        return;
    }
    if (ActiveGpu().vsync_mode == PSYZ_VSYNC_OFF || ActiveGpu().vsync_mode == PSYZ_VSYNC_LIMITLESS)
    {
        SetDriverVsync(false);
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
    if (match && SetDriverVsync(true))
    {
        ActiveGpu().use_driver_vsync = true;
        core::Log::Info("psyz", "detected {:.2f} Hz monitor, use driver VSync", detected);
    }
    else
    {
        SetDriverVsync(false);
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

void SetWindowSizeInPixels(int width, int height)
{
    if (ActiveGpu().window == nullptr)
    {
        return;
    }
    ActiveGpu().win_w = width;
    ActiveGpu().win_h = height;
    float density = SDL_GetWindowPixelDensity(ActiveGpu().window);
    if (density <= 0.0F)
    {
        density = 1.0F;
    }
    constexpr float kRoundHalf = 0.5F;
    SDL_SetWindowSize(ActiveGpu().window,
                      static_cast<int>((static_cast<float>(width) / density) + kRoundHalf),
                      static_cast<int>((static_cast<float>(height) / density) + kRoundHalf));
}

void SetFullscreenState(bool fullscreen)
{
    ActiveGpu().fullscreen = fullscreen;
    if (ActiveGpu().window == nullptr)
    {
        return;
    }
    if (!SDL_SetWindowFullscreen(ActiveGpu().window, ActiveGpu().fullscreen))
    {
        ActiveGpu().fullscreen = !ActiveGpu().fullscreen;
        return;
    }
    SDL_SyncWindow(ActiveGpu().window);
    SDL_GetWindowSizeInPixels(ActiveGpu().window, &ActiveGpu().win_w, &ActiveGpu().win_h);
}

void QuitPlatform()
{
    if (ActiveGpu().event_watch_installed)
    {
        SDL_RemoveEventWatch(OnAppEvent, nullptr);
        ActiveGpu().event_watch_installed = false;
    }
    if (ActiveGpu().overlay_destroy_cb != nullptr)
    {
        ActiveGpu().overlay_destroy_cb();
    }
    if (ActiveGpu().device != nullptr)
    {
        ReleaseGpuResources();
        if (ActiveGpu().swapchain_ok)
        {
            SDL_ReleaseWindowFromGPUDevice(ActiveGpu().device, ActiveGpu().window);
            ActiveGpu().swapchain_ok = false;
        }
        SDL_DestroyGPUDevice(ActiveGpu().device);
        ActiveGpu().device = nullptr;
    }
    if (ActiveGpu().window != nullptr)
    {
        SDL_DestroyWindow(ActiveGpu().window);
        ActiveGpu().window = nullptr;
        ActiveGpu().window_visible = false;
    }
    Psyz_AudioDestroy();
    if (ActiveGpu().d3d_compiler != nullptr)
    {
        SDL_UnloadObject(ActiveGpu().d3d_compiler);
        ActiveGpu().d3d_compiler = nullptr;
    }
    SDL_Quit();
    ActiveGpu().initialized = false;
    ActiveGpu().init_ok = false;
    ActiveGpu().swapchain_acquire_warned = false;
    ActiveGpu().applied_present_mode = -1;
}

void PollEvents()
{
    SDL_Event event{};
    while (SDL_PollEvent(&event))
    {
        if (ActiveGpu().overlay_event_cb != nullptr)
        {
            ActiveGpu().overlay_event_cb(&event);
        }
        HandleSdlEvent(event);
    }
}

void ApplyPendingDisplaySettings()
{
    if (ActiveGpu().device == nullptr || !ActiveGpu().init_ok ||
        (!ActiveGpu().fullscreen_dirty && !ActiveGpu().vsync_dirty))
    {
        return;
    }
    Draw_FlushBuffer();
    SubmitCmdAndWait();
    SDL_WaitForGPUIdle(ActiveGpu().device);
    if (ActiveGpu().fullscreen_dirty)
    {
        ActiveGpu().fullscreen_dirty = false;
        if (ActiveGpu().pending_fullscreen != ActiveGpu().fullscreen)
        {
            SetFullscreenState(ActiveGpu().pending_fullscreen);
        }
    }
    if (ActiveGpu().vsync_dirty)
    {
        ActiveGpu().vsync_dirty = false;
        ActiveGpu().vsync_mode = ActiveGpu().pending_vsync_mode;
        ConfigureVSync(ActiveGpu().target_fps);
    }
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
        ActiveGpu().frame_deadline += period;
        if (now > ActiveGpu().frame_deadline + period)
        {
            ActiveGpu().frame_deadline = now;
        }
        else if (now < ActiveGpu().frame_deadline)
        {
            SDL_DelayPrecise(SDL_NS_PER_SECOND * (ActiveGpu().frame_deadline - now) /
                             ActiveGpu().perf_freq);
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
    if (ActiveGpu().device == nullptr && !InitPlatform())
    {
        return;
    }
    ApplyPendingInternalRes();
    if (ActiveGpu().cur_disp_w != ActiveGpu().disp_w ||
        ActiveGpu().cur_disp_h != ActiveGpu().disp_h ||
        (ActiveGpu().window != nullptr && !ActiveGpu().window_visible))
    {
        if (ActiveGpu().window != nullptr && !ActiveGpu().window_visible)
        {
            SetWindowSizeInPixels(kDefaultWindowWidth, kDefaultWindowHeight);
        }
        ActiveGpu().cur_disp_w = ActiveGpu().disp_w;
        ActiveGpu().cur_disp_h = ActiveGpu().disp_h;
    }
    if (ActiveGpu().window != nullptr && !ActiveGpu().window_visible)
    {
        SDL_ShowWindow(ActiveGpu().window);
        SDL_SyncWindow(ActiveGpu().window);
        ActiveGpu().window_visible = true;
        PollEvents();
    }
}

} // namespace gpu_detail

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

void SetHeadlessMode(bool headless)
{
    ActiveGpu().headless_mode = headless;
}

OverlayGpuPrepareFn SetOverlayGpuPrepareCallback(OverlayGpuPrepareFn callback)
{
    const OverlayGpuPrepareFn prev = ActiveGpu().overlay_prepare_cb;
    ActiveGpu().overlay_prepare_cb = callback;
    return prev;
}

void SetFullscreen(bool fullscreen)
{
    if (fullscreen == ActiveGpu().pending_fullscreen && !ActiveGpu().fullscreen_dirty)
    {
        return;
    }
    ActiveGpu().pending_fullscreen = fullscreen;
    ActiveGpu().fullscreen_dirty = true;
}

bool IsFullscreen()
{
    return ActiveGpu().fullscreen_dirty ? ActiveGpu().pending_fullscreen : ActiveGpu().fullscreen;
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
    if (ActiveGpu().device == nullptr)
    {
        return "none";
    }
    const char* name = SDL_GetGPUDeviceDriver(ActiveGpu().device);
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

VideoStats GetVideoStats()
{
    VideoStats out{};
    out.frame_time_ms = ActiveGpu().stats.last_frame_time_us / kMicrosPerMs;
    out.draw_time_ms = ActiveGpu().stats.last_draw_time_us / kMicrosPerMs;
    out.fps = out.frame_time_ms > 0.0 ? (kMsPerSecond / out.frame_time_ms) : 0.0;
    out.internal_res = ActiveGpu().internal_res;
    out.gpu_batches = ActiveGpu().last_batches;
    out.gpu_triangles = ActiveGpu().last_triangles;
    out.gpu_hazard_flushes = ActiveGpu().last_hazard_flushes;
    out.driver_vsync = ActiveGpu().stats.using_driver_vsync;
    return out;
}

bool QuitRequested()
{
    return SDL_GetAtomicInt(&ActiveGpu().quit_requested) != 0;
}

void RequestQuit()
{
    SDL_SetAtomicInt(&ActiveGpu().quit_requested, 1);
}

void ShutdownPlatform()
{
    QuitPlatform();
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
    if (ActiveGpu().init_ok && ActiveGpu().vram_1x != nullptr)
    {
        const SDL_Rect full{0, 0, kVramWidth, kVramHeight};
        FillTargetRect(ActiveGpu().vram_1x, kVramWidth, kVramHeight, full, 0, 0, 0);
        MarkVramDirty(full);
        if (ActiveGpu().internal_res > 1U && ActiveGpu().display_nx != nullptr)
        {
            FillTargetRect(ActiveGpu().display_nx, kVramWidth * ActiveGpu().internal_res,
                           kVramHeight * ActiveGpu().internal_res,
                           ScaleRect(full, ActiveGpu().internal_res), 0, 0, 0);
        }
    }
}

} // namespace psx

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    using namespace psx::gpu_detail;

    bool InitPlatform(void)
    {
        if (ActiveGpu().initialized)
        {
            return ActiveGpu().init_ok;
        }
        ActiveGpu().initialized = true;
        if (!CreateDeviceAndWindow() || !CreateBuffersAndTextures() || !CreatePipelines())
        {
            return false;
        }
#ifdef __linux__
        prctl(PR_SET_TIMERSLACK, 1);
#endif
        ActiveGpu().perf_freq = SDL_GetPerformanceFrequency();
        ActiveGpu().last_frame_time = SDL_GetPerformanceCounter();
        ActiveGpu().finish_time = ActiveGpu().last_frame_time;
        ActiveGpu().event_watch_installed = SDL_AddEventWatch(OnAppEvent, nullptr);
        ActiveGpu().vsync_mode = ActiveGpu().pending_vsync_mode;
        ActiveGpu().vsync_dirty = false;
        UpdateTargetFramerate(kNtscFps);
        ActiveGpu().init_ok = true;
        if (ActiveGpu().overlay_init_cb != nullptr && ActiveGpu().window != nullptr)
        {
            ActiveGpu().overlay_init_cb(ActiveGpu().window, ActiveGpu().device);
        }
        if (ActiveGpu().pending_fullscreen || ActiveGpu().fullscreen)
        {
            ActiveGpu().fullscreen_dirty = false;
            SetFullscreenState(true);
        }
        return true;
    }

    void ResetPlatform(void)
    {
        ActiveGpu().cur_tpage = 0;
        ActiveGpu().internal_res = 1U;
        ActiveGpu().pending_internal_res = 1U;
        QuitPlatform();
    }

    void Psyz_SetTitle(const char* str)
    {
        std::strncpy(ActiveGpu().title.data(), str, ActiveGpu().title.size() - 1);
        ActiveGpu().title.back() = '\0';
        if (ActiveGpu().window != nullptr)
        {
            SDL_SetWindowTitle(ActiveGpu().window, ActiveGpu().title.data());
        }
    }

    int Psyz_QuitRequested(void)
    {
        return SDL_GetAtomicInt(&ActiveGpu().quit_requested) != 0 ? 1 : 0;
    }

    int Psyz_VideoVSync(int mode)
    {
        if (SDL_GetAtomicInt(&ActiveGpu().timing_reset) != 0)
        {
            SDL_SetAtomicInt(&ActiveGpu().timing_reset, 0);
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
            PollEvents();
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
        if (ActiveGpu().device == nullptr)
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
        return prev;
    }

    PsyzOverlayRenderCB_SDL3GPU Psyz_OverlayRender_SDL3GPU(PsyzOverlayRenderCB_SDL3GPU cb)
    {
        PsyzOverlayRenderCB_SDL3GPU prev = ActiveGpu().overlay_render_cb;
        ActiveGpu().overlay_render_cb = cb;
        return prev;
    }

    PsyzOverlayEventCB_SDL3 Psyz_OverlayEvent_SDL3(PsyzOverlayEventCB_SDL3 cb)
    {
        PsyzOverlayEventCB_SDL3 prev = ActiveGpu().overlay_event_cb;
        ActiveGpu().overlay_event_cb = cb;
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

    void MyPadInit(int mode)
    {
        (void)mode;
    }

    void Psyz_PadsPoll(void)
    {
        PollEvents();
    }
}
// NOLINTEND(readability-identifier-naming)
