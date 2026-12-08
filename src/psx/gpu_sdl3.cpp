#include "psx/backend.h"
#include "psx/psyq/libgpu.h"
#include "psx/shaders/psx_hlsl.h"
#include "psx/shaders/psx_msl.h"
#include "psx/shaders/psx_spv.h"

#include "core/log.h"
#include <SDL3/SDL.h>
#include <psyz/overlay.h>
#include <psyz/overlay_sdl3.h>
#include <psyz/overlay_sdl3_gpu.h>
#include <psyz/video.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <span>
#include <utility>
#include <vector>

#ifdef __linux__
#include <linux/prctl.h>
#include <sys/prctl.h>
#endif

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    int Psyz_AudioIsPaused(void);
    void Psyz_AudioPause(void);
    void Psyz_AudioUnpause(void);

    // PsyZ defines u_long as pointer-sized (unsigned long long on _WIN64, unsigned long elsewhere).
    using GpuPacketWord = std::uintptr_t;

    struct ParamDrawTexpageMode
    {
        std::uint32_t tex_x : 4 = 0;
        std::uint32_t tex_y : 1 = 0;
        std::uint32_t semi_transparency : 2 = 0;
        std::uint32_t bpp : 2 = 0;
        std::uint32_t dither : 1 = 0;
        std::uint32_t dfe : 1 = 0;
        std::uint32_t tex_y_extra_vram : 1 = 0;
        std::uint32_t tex_flip_x : 1 = 0;
        std::uint32_t tex_flip_y : 1 = 0;
    };

    struct DisplayMode
    {
        unsigned int horizontal_resolution : 2 = 0;
        unsigned int vertical_resolution : 1 = 0;
        unsigned int pal : 1 = 0;
        unsigned int rgb24 : 1 = 0;
        unsigned int interlaced : 1 = 0;
        unsigned int horizontal_resolution_384 : 1 = 0;
        unsigned int reversed : 1 = 0;
        unsigned int : 24;
    };

    void Draw_FlushBuffer(void);
    void Draw_ResetBuffer(void);
    int Draw_ExequeSync(void);
    bool InitPlatform(void);
}

// NOLINTEND(readability-identifier-naming)

namespace
{
constexpr int kVramWidth = 1024;
constexpr int kVramHeight = 512;
constexpr std::uint32_t kVramBytes = static_cast<std::uint32_t>(kVramWidth) * kVramHeight * 4U;
constexpr int kDefaultWindowWidth = 1280;
constexpr int kDefaultWindowHeight = 960;
constexpr unsigned kMaxInternalRes = 8U;
constexpr unsigned kAutoInternalResMax = 4U;
constexpr unsigned kMaxTextureDim = 16384U;
constexpr std::uint32_t kUploadAlign = 16U;
constexpr std::size_t kMaxVertices = 4096;
constexpr std::size_t kMaxIndices = (kMaxVertices / 4) * 6;
constexpr std::size_t kMaxPendingStores = 16;
constexpr std::uint32_t kReadbackAlign = 512U;
constexpr std::size_t kMaxFramesInFlight = 2;
constexpr double kNtscFps = 59.94;
constexpr double kPalFps = 50.0;
constexpr double kMicrosPerSecond = 1000000.0;
constexpr float kAspectFourThirds = 4.0F / 3.0F;
constexpr float kBaseHorizRange = 256.0F;
constexpr int kHorizRangeDivisor = 10;
constexpr double kRefreshTolerance = 0.05;
constexpr double kDefaultMonitorHz = 60.0;

constexpr std::uint16_t kTpageMask = 0x01FFU;
constexpr std::uint16_t kTpageDitherFlag = 0x0200U;
constexpr std::uint16_t kTpagePolygonBit = 0x2000U;
constexpr std::uint16_t kTpageDitherBit = 0x4000U;
constexpr std::uint16_t kTpageNoTextureBit = 0x8000U;
constexpr std::uint8_t kPrimSemiTrans = 0x02U;
constexpr std::uint8_t kPrimTextured = 0x04U;
constexpr std::uint8_t kPrimExtraVertex = 0x08U;
constexpr std::uint8_t kPrimGouraud = 0x10U;
constexpr std::uint8_t kPrimTriangle = 0x20U;
constexpr std::uint8_t kPrimTypeMask = 0x60U;
constexpr std::uint8_t kPrimLineFlag = 0x40U;
constexpr std::uint8_t kPrimTileFlag = 0x60U;
constexpr std::uint8_t kNeutralTint = 0x80U;
constexpr std::uint8_t kSemiAlpha = 0x80U;
constexpr std::uint8_t kOpaqueAlpha = 0xFFU;
constexpr std::uint32_t kDefaultTwin = 0x0000FFFFU;
constexpr int kCoordMask11 = 0x7FF;
constexpr int kCoordSign11 = 1024;
constexpr int kChannel5Max = 31;
constexpr int kChannel8Max = 255;
constexpr int kChannel5Round = 15;
constexpr int kChannel8Round = 127;
constexpr unsigned kColor8To5Shift = 3U;
constexpr std::size_t kAlphaChannel = 3U;
constexpr std::size_t kTriVertices = 3U;
constexpr std::size_t kQuadVertices = 4U;
constexpr std::size_t kTriIndices = 3U;
constexpr std::size_t kQuadIndices = 6U;
constexpr Uint32 kClearQuadVertices = 4U;
constexpr std::uint32_t kHalfWordMask = 0xFFFFU;
constexpr unsigned kHalfWordShift = 16U;
constexpr std::uint32_t kByteMask = 0xFFU;
constexpr unsigned kByteShift = 8U;
constexpr unsigned kTopByteShift = 24U;
constexpr unsigned kTwoBitMask = 3U;
constexpr std::uint32_t kTileWidthMask = 0x3FFU;
constexpr std::uint32_t kTileHeightMask = 0x1FFU;
constexpr std::size_t kVramPixels = static_cast<std::size_t>(kVramWidth) * kVramHeight;
constexpr std::size_t kVramRgb5551Bytes = kVramPixels * sizeof(std::uint16_t);
constexpr double kMsPerSecond = 1000.0;
constexpr double kMicrosPerMs = 1000.0;
constexpr std::uint16_t kStpMask = 0x8000U;
constexpr std::uint8_t kAlphaThreshold = 0x80U;
constexpr std::size_t kTitleCapacity = 256;
constexpr int kRgb24BytesPerPixel = 3;
constexpr int kRgbaBytesPerPixel = 4;
constexpr std::uint32_t kDefaultDisplayWidth = 256;
constexpr std::uint32_t kDefaultDisplayHeight = 240;
constexpr std::uint32_t kWidth320 = 320;
constexpr std::uint32_t kWidth384 = 384;
constexpr std::uint32_t kWidth512 = 512;
constexpr std::uint32_t kWidth640 = 640;
constexpr std::uint32_t kHeight480 = 480;

struct GpuVertex
{
    std::int16_t x = 0;
    std::int16_t y = 0;
    std::int16_t u = 0;
    std::int16_t v = 0;
    std::uint16_t clut = 0;
    std::uint16_t tpage = 0;
    std::uint8_t r = 0;
    std::uint8_t g = 0;
    std::uint8_t b = 0;
    std::uint8_t a = 0;
    std::uint32_t twin = kDefaultTwin;
    std::int16_t u_min = 0;
    std::int16_t v_min = 0;
    std::int16_t u_max = 0;
    std::int16_t v_max = 0;
};

struct ClearVertex
{
    std::int16_t x = 0;
    std::int16_t y = 0;
    std::uint8_t r = 0;
    std::uint8_t g = 0;
    std::uint8_t b = 0;
    std::uint8_t a = 0;
};

struct VertexUbo
{
    float draw_offset_x = 0.0F;
    float draw_offset_y = 0.0F;
    float half_pixel_x = 0.0F;
    float half_pixel_y = 0.0F;
    float target_width = 0.0F;
    float target_height = 0.0F;
    float pad0 = 0.0F;
    float pad1 = 0.0F;
};

struct FragUbo
{
    std::uint32_t set_mask = 0;
    std::uint32_t check_mask = 0;
    std::uint32_t use_dst = 0;
    std::uint32_t dither_scale = 1;
};

struct ClearUbo
{
    float target_width = 0.0F;
    float target_height = 0.0F;
    float pad0 = 0.0F;
    float pad1 = 0.0F;
};

struct ReadbackEntry
{
    std::uint32_t offset = 0;
    int w = 0;
    int h = 0;
    GpuPacketWord* dst = nullptr;
};

struct GpuState
{
    SDL_Window* window = nullptr;
    SDL_GPUDevice* device = nullptr;
    bool swapchain_ok = false;
    bool initialized = false;
    bool init_ok = false;
    bool window_visible = false;
    bool fullscreen = false;
    bool debug_show_vram = false;
    bool present_linear = false;
    bool aspect_fill = false;
    bool dither_force_on = false;
    bool event_watch_installed = false;

    SDL_AtomicInt quit_requested{0};
    SDL_AtomicInt in_background{0};
    SDL_AtomicInt timing_reset{0};
    SDL_AtomicInt resume_audio{0};

    SDL_GPUTexture* vram_1x = nullptr;
    SDL_GPUTexture* vram_sample = nullptr;
    SDL_GPUTexture* display_nx = nullptr;
    SDL_GPUTexture* dst_nx = nullptr;
    SDL_GPUTexture* present_tex = nullptr;
    unsigned present_tex_w = 0;
    unsigned present_tex_h = 0;
    SDL_GPUTexture* rgb24_tex = nullptr;
    unsigned rgb24_tex_w = 0;
    unsigned rgb24_tex_h = 0;
    bool rgb24_dirty = true;
    std::vector<std::uint16_t> rgb24_shadow;
    bool rgb24_shadow_valid = false;
    SDL_GPUSampler* sampler = nullptr;
    SDL_GPUBuffer* vbuf = nullptr;
    SDL_GPUBuffer* ibuf = nullptr;
    SDL_GPUBuffer* clear_vbuf = nullptr;
    SDL_GPUTransferBuffer* vtx_transfer = nullptr;
    SDL_GPUTransferBuffer* upload_transfer = nullptr;
    SDL_GPUTransferBuffer* download_transfer = nullptr;
    std::uint32_t upload_used = 0;
    bool upload_needs_cycle = true;
    SDL_GPUGraphicsPipeline* psx_pipe = nullptr;
    SDL_GPUGraphicsPipeline* clear_pipe = nullptr;
    SDL_GPUCommandBuffer* cmd = nullptr;
    std::array<SDL_GPUFence*, kMaxFramesInFlight> frame_fences{};
    std::size_t frame_fence_idx = 0;

    std::array<ReadbackEntry, kMaxPendingStores> readbacks{};
    std::size_t readback_count = 0;
    std::uint32_t readback_used = 0;
    SDL_GPUFence* readback_fence = nullptr;

    std::array<GpuVertex, kMaxVertices> vertices{};
    std::array<std::uint16_t, kMaxIndices> indices{};
    std::size_t vertex_count = 0;
    std::size_t index_count = 0;
    bool batch_has_texture = false;
    bool batch_has_semitrans = false;
    SDL_Rect pending_box{0, 0, 0, 0};
    SDL_Rect vram_dirty{0, 0, 0, 0};

    std::uint16_t cur_tpage = 0;
    std::uint32_t cur_twin = kDefaultTwin;
    bool tex_flip_x = false;
    bool tex_flip_y = false;
    bool dither_flag = false;
    bool set_mask = false;
    bool check_mask = false;
    unsigned grid_src_w = 1;
    unsigned grid_dst_w = 1;

    bool disp_on = false;
    bool display_rgb24 = false;
    int disp_x = 0;
    int disp_y = 0;
    int disp_w = static_cast<int>(kDefaultDisplayWidth);
    int disp_h = static_cast<int>(kDefaultDisplayHeight);
    int cur_disp_w = -1;
    int cur_disp_h = -1;
    int disp_horiz = static_cast<int>(kDefaultDisplayWidth);
    int draw_offset_x = 0;
    int draw_offset_y = 0;
    int area_start_x = 0;
    int area_start_y = 0;
    int area_end_x = kVramWidth - 1;
    int area_end_y = kVramHeight - 1;
    SDL_Rect scissor{0, 0, kVramWidth, kVramHeight};

    unsigned internal_res = 1;
    unsigned pending_internal_res = 1;
    int win_w = kDefaultWindowWidth;
    int win_h = kDefaultWindowHeight;
    PsyzAspectMode aspect_mode = PSYZ_ASPECT_DISPLAY;
    PsyzVsyncMode vsync_mode = PSYZ_VSYNC_AUTO;
    PsyzVsyncMode pending_vsync_mode = PSYZ_VSYNC_AUTO;
    bool vsync_dirty = false;
    bool pending_fullscreen = false;
    bool fullscreen_dirty = false;
    int applied_present_mode = -1;
    PsyzDitherMode dither_mode = PSYZ_DITHER_AUTO;
    PsyzSize res_request{0, 0};
    PsyzAnchor anchor = PSYZ_ANCHOR_CENTER;
    PsyzSize simulated_display{0, 0};
    bool use_driver_vsync = false;

    double target_fps = kNtscFps;
    double target_frame_us = kMicrosPerSecond / kNtscFps;
    std::uint64_t perf_freq = 0;
    std::uint64_t last_frame_time = 0;
    std::uint64_t finish_time = 0;
    std::uint64_t frame_deadline = 0;
    PsyzVideoStats stats{};
    std::uint32_t frame_batches = 0;
    std::uint32_t frame_triangles = 0;
    std::uint32_t frame_hazard_flushes = 0;
    std::uint32_t last_batches = 0;
    std::uint32_t last_triangles = 0;
    std::uint32_t last_hazard_flushes = 0;
    std::vector<std::uint8_t> vram_rgba_scratch;

    std::array<char, kTitleCapacity> title{"PSY-Z"};

    PsyzOverlayInitCB_SDL3GPU overlay_init_cb = nullptr;
    psx::OverlayGpuPrepareFn overlay_prepare_cb = nullptr;
    PsyzOverlayRenderCB_SDL3GPU overlay_render_cb = nullptr;
    PsyzOverlayEventCB_SDL3 overlay_event_cb = nullptr;
    PsyzOverlayFrameCB overlay_frame_cb = nullptr;
    PsyzOverlayDestroyCB overlay_destroy_cb = nullptr;
};

GpuState s_gpu;

std::int16_t Sign11(std::int16_t value)
{
    return static_cast<std::int16_t>(((value & kCoordMask11) ^ kCoordSign11) - kCoordSign11);
}

std::uint8_t Color5To8(unsigned c5)
{
    return static_cast<std::uint8_t>(((c5 * kChannel8Max) + kChannel5Round) / kChannel5Max);
}

unsigned Color8To5(unsigned c8)
{
    return ((c8 * kChannel5Max) + kChannel8Round) / kChannel8Max;
}

std::uint8_t To15BitChannel(std::uint8_t c)
{
    return Color5To8(static_cast<unsigned>(c) >> kColor8To5Shift);
}

void ConvertRgb5551ToRgba(const std::uint16_t* src, std::uint8_t* dst, std::size_t pixels)
{
    constexpr unsigned kShiftG = 5U;
    constexpr unsigned kShiftB = 10U;
    for (std::size_t i = 0; i < pixels; ++i)
    {
        const std::uint16_t v = src[i];
        dst[0] = Color5To8(v & kChannel5Max);
        dst[1] = Color5To8((v >> kShiftG) & kChannel5Max);
        dst[2] = Color5To8((v >> kShiftB) & kChannel5Max);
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

bool RectsIntersect(const SDL_Rect& a, const SDL_Rect& b)
{
    return a.w > 0 && a.h > 0 && b.w > 0 && b.h > 0 && a.x < b.x + b.w && b.x < a.x + a.w &&
           a.y < b.y + b.h && b.y < a.y + a.h;
}

SDL_Rect UnionRect(const SDL_Rect& a, const SDL_Rect& b)
{
    if (a.w <= 0 || a.h <= 0)
    {
        return b;
    }
    if (b.w <= 0 || b.h <= 0)
    {
        return a;
    }
    const int x0 = std::min(a.x, b.x);
    const int y0 = std::min(a.y, b.y);
    const int x1 = std::max(a.x + a.w, b.x + b.w);
    const int y1 = std::max(a.y + a.h, b.y + b.h);
    return {x0, y0, x1 - x0, y1 - y0};
}

SDL_Rect ClampToVram(const SDL_Rect& r)
{
    const int x0 = std::clamp(r.x, 0, kVramWidth);
    const int y0 = std::clamp(r.y, 0, kVramHeight);
    const int x1 = std::clamp(r.x + r.w, 0, kVramWidth);
    const int y1 = std::clamp(r.y + r.h, 0, kVramHeight);
    return {x0, y0, std::max(0, x1 - x0), std::max(0, y1 - y0)};
}

SDL_Rect ScaleRect(const SDL_Rect& r, unsigned scale)
{
    const int n = static_cast<int>(scale);
    return {r.x * n, r.y * n, r.w * n, r.h * n};
}

bool Rgb24Overlaps(const SDL_Rect& r)
{
    if (!s_gpu.display_rgb24 || r.w <= 0 || r.h <= 0)
    {
        return false;
    }
    const int words = ((s_gpu.disp_w * kRgb24BytesPerPixel) + 1) / 2;
    const SDL_Rect rgb_rect{s_gpu.disp_x, s_gpu.disp_y, std::min(words, kVramWidth - s_gpu.disp_x),
                            s_gpu.disp_h};
    return RectsIntersect(rgb_rect, r);
}

void MarkVramDirty(const SDL_Rect& rect)
{
    const SDL_Rect clamped = ClampToVram(rect);
    if (clamped.w <= 0 || clamped.h <= 0)
    {
        return;
    }
    if (Rgb24Overlaps(clamped))
    {
        s_gpu.rgb24_dirty = true;
    }
    s_gpu.vram_dirty = UnionRect(s_gpu.vram_dirty, clamped);
}

SDL_GPUCommandBuffer* AcquireCmd()
{
    if (s_gpu.cmd == nullptr && s_gpu.device != nullptr)
    {
        s_gpu.cmd = SDL_AcquireGPUCommandBuffer(s_gpu.device);
        if (s_gpu.cmd == nullptr)
        {
            core::Log::Error("psyz", "SDL_AcquireGPUCommandBuffer: {}", SDL_GetError());
        }
    }
    return s_gpu.cmd;
}

void SubmitCmd()
{
    if (s_gpu.cmd != nullptr)
    {
        SDL_SubmitGPUCommandBuffer(s_gpu.cmd);
        s_gpu.cmd = nullptr;
        s_gpu.upload_used = 0;
        s_gpu.upload_needs_cycle = true;
    }
}

void SubmitCmdAndWait()
{
    if (s_gpu.cmd == nullptr)
    {
        return;
    }
    SDL_GPUFence* fence = SDL_SubmitGPUCommandBufferAndAcquireFence(s_gpu.cmd);
    s_gpu.cmd = nullptr;
    s_gpu.upload_used = 0;
    s_gpu.upload_needs_cycle = true;
    if (fence != nullptr)
    {
        SDL_WaitForGPUFences(s_gpu.device, true, &fence, 1);
        SDL_ReleaseGPUFence(s_gpu.device, fence);
    }
}

void SubmitFrame()
{
    if (s_gpu.cmd == nullptr)
    {
        return;
    }
    if (s_gpu.swapchain_ok)
    {
        SubmitCmd();
        return;
    }
    SDL_GPUFence*& fence = s_gpu.frame_fences[s_gpu.frame_fence_idx];
    if (fence != nullptr)
    {
        SDL_WaitForGPUFences(s_gpu.device, true, &fence, 1);
        SDL_ReleaseGPUFence(s_gpu.device, fence);
    }
    fence = SDL_SubmitGPUCommandBufferAndAcquireFence(s_gpu.cmd);
    s_gpu.cmd = nullptr;
    s_gpu.upload_used = 0;
    s_gpu.upload_needs_cycle = true;
    s_gpu.frame_fence_idx = (s_gpu.frame_fence_idx + 1) % kMaxFramesInFlight;
}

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
    static SDL_SharedObject* s_d3d = SDL_LoadObject("d3dcompiler_47.dll");
    if (s_d3d == nullptr)
    {
        core::Log::Error("psyz", "cannot load d3dcompiler_47.dll for D3D12 shaders");
        return false;
    }
    const SDL_FunctionPointer raw_proc = SDL_LoadFunction(s_d3d, "D3DCompile");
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
    const SDL_GPUShaderFormat formats = SDL_GetGPUShaderFormats(s_gpu.device);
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
    SDL_GPUShader* shader = SDL_CreateGPUShader(s_gpu.device, &info);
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
    SDL_GPUGraphicsPipeline* pipe = SDL_CreateGPUGraphicsPipeline(s_gpu.device, &info);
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
    SDL_GPUGraphicsPipeline* pipe = SDL_CreateGPUGraphicsPipeline(s_gpu.device, &info);
    if (pipe == nullptr)
    {
        core::Log::Error("psyz", "SDL_CreateGPUGraphicsPipeline (clear): {}", SDL_GetError());
    }
    return pipe;
}

SDL_GPUTexture* CreateVramTexture(unsigned width, unsigned height, SDL_GPUTextureUsageFlags usage)
{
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
    return SDL_CreateGPUTexture(s_gpu.device, &info);
}

bool CreateVramAndSampler()
{
    const SDL_GPUTextureUsageFlags rw_usage =
        SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
    s_gpu.vram_1x = CreateVramTexture(kVramWidth, kVramHeight, rw_usage);
    s_gpu.vram_sample = CreateVramTexture(kVramWidth, kVramHeight, SDL_GPU_TEXTUREUSAGE_SAMPLER);
    const SDL_GPUSamplerCreateInfo sampler_info{
        .min_filter = SDL_GPU_FILTER_NEAREST,
        .mag_filter = SDL_GPU_FILTER_NEAREST,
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
    s_gpu.sampler = SDL_CreateGPUSampler(s_gpu.device, &sampler_info);
    return s_gpu.vram_1x != nullptr && s_gpu.vram_sample != nullptr && s_gpu.sampler != nullptr;
}

bool CreateBuffersAndTextures()
{
    if (!CreateVramAndSampler())
    {
        return false;
    }
    const SDL_GPUBufferCreateInfo vb_info{SDL_GPU_BUFFERUSAGE_VERTEX,
                                          static_cast<Uint32>(kMaxVertices * sizeof(GpuVertex)), 0};
    const SDL_GPUBufferCreateInfo ib_info{
        SDL_GPU_BUFFERUSAGE_INDEX, static_cast<Uint32>(kMaxIndices * sizeof(std::uint16_t)), 0};
    const SDL_GPUBufferCreateInfo cb_info{
        SDL_GPU_BUFFERUSAGE_VERTEX, static_cast<Uint32>(kQuadVertices * sizeof(ClearVertex)), 0};
    s_gpu.vbuf = SDL_CreateGPUBuffer(s_gpu.device, &vb_info);
    s_gpu.ibuf = SDL_CreateGPUBuffer(s_gpu.device, &ib_info);
    s_gpu.clear_vbuf = SDL_CreateGPUBuffer(s_gpu.device, &cb_info);

    const SDL_GPUTransferBufferCreateInfo vtx_tb{
        SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD,
        static_cast<Uint32>((kMaxVertices * sizeof(GpuVertex)) +
                            (kMaxIndices * sizeof(std::uint16_t))),
        0};
    const SDL_GPUTransferBufferCreateInfo up_tb{SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, kVramBytes, 0};
    const SDL_GPUTransferBufferCreateInfo dn_tb{SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD, kVramBytes,
                                                0};
    s_gpu.vtx_transfer = SDL_CreateGPUTransferBuffer(s_gpu.device, &vtx_tb);
    s_gpu.upload_transfer = SDL_CreateGPUTransferBuffer(s_gpu.device, &up_tb);
    s_gpu.download_transfer = SDL_CreateGPUTransferBuffer(s_gpu.device, &dn_tb);

    return s_gpu.vbuf != nullptr && s_gpu.ibuf != nullptr && s_gpu.clear_vbuf != nullptr &&
           s_gpu.vtx_transfer != nullptr && s_gpu.upload_transfer != nullptr &&
           s_gpu.download_transfer != nullptr;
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
        s_gpu.psx_pipe = CreatePsxPipeline(psx_vs, psx_fs);
        s_gpu.clear_pipe = CreateClearPipeline(clr_vs, clr_fs);
    }
    if (psx_vs != nullptr)
    {
        SDL_ReleaseGPUShader(s_gpu.device, psx_vs);
    }
    if (psx_fs != nullptr)
    {
        SDL_ReleaseGPUShader(s_gpu.device, psx_fs);
    }
    if (clr_vs != nullptr)
    {
        SDL_ReleaseGPUShader(s_gpu.device, clr_vs);
    }
    if (clr_fs != nullptr)
    {
        SDL_ReleaseGPUShader(s_gpu.device, clr_fs);
    }
    return s_gpu.psx_pipe != nullptr && s_gpu.clear_pipe != nullptr;
}

void ReleaseScaledTargets()
{
    if (s_gpu.display_nx != nullptr)
    {
        SDL_ReleaseGPUTexture(s_gpu.device, s_gpu.display_nx);
        s_gpu.display_nx = nullptr;
    }
    if (s_gpu.dst_nx != nullptr)
    {
        SDL_ReleaseGPUTexture(s_gpu.device, s_gpu.dst_nx);
        s_gpu.dst_nx = nullptr;
    }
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

void BlitTexture(SDL_GPUTexture* src, const SDL_Rect& s, SDL_GPUTexture* dst, const SDL_Rect& d,
                 bool clear, bool linear = false)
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

unsigned ResolveTargetInternalRes()
{
    if (s_gpu.pending_internal_res == PSYZ_INTERNAL_RES_AUTO)
    {
        const int denom = std::max(1, s_gpu.disp_h);
        const auto auto_scale = static_cast<unsigned>(std::max(1, s_gpu.win_h / denom));
        return ClampInternalRes(std::min(auto_scale, kAutoInternalResMax));
    }
    return ClampInternalRes(s_gpu.pending_internal_res);
}

void ApplyPendingInternalRes()
{
    if (s_gpu.device == nullptr || !s_gpu.init_ok)
    {
        return;
    }
    const unsigned next = ResolveTargetInternalRes();
    if (next == s_gpu.internal_res)
    {
        return;
    }
    Draw_FlushBuffer();
    SubmitCmdAndWait();
    SDL_WaitForGPUIdle(s_gpu.device);
    ReleaseScaledTargets();
    if (next > 1U)
    {
        const unsigned w = static_cast<unsigned>(kVramWidth) * next;
        const unsigned h = static_cast<unsigned>(kVramHeight) * next;
        s_gpu.display_nx = CreateVramTexture(
            w, h, SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER);
        s_gpu.dst_nx = CreateVramTexture(w, h, SDL_GPU_TEXTUREUSAGE_SAMPLER);
        if (s_gpu.display_nx == nullptr || s_gpu.dst_nx == nullptr)
        {
            ReleaseScaledTargets();
            s_gpu.internal_res = 1U;
            s_gpu.pending_internal_res = 1U;
            return;
        }
        const SDL_Rect full{0, 0, kVramWidth, kVramHeight};
        BlitTexture(s_gpu.vram_1x, full, s_gpu.display_nx, ScaleRect(full, next), false);
    }
    s_gpu.internal_res = next;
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
    void* mapped = SDL_MapGPUTransferBuffer(s_gpu.device, s_gpu.vtx_transfer, true);
    if (mapped == nullptr)
    {
        return;
    }
    std::memcpy(mapped, quad.data(), sizeof(quad));
    SDL_UnmapGPUTransferBuffer(s_gpu.device, s_gpu.vtx_transfer);

    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    const SDL_GPUTransferBufferLocation src{s_gpu.vtx_transfer, 0};
    const SDL_GPUBufferRegion dst{s_gpu.clear_vbuf, 0, static_cast<Uint32>(sizeof(quad))};
    SDL_UploadToGPUBuffer(copy, &src, &dst, true);
    SDL_EndGPUCopyPass(copy);

    SDL_GPUColorTargetInfo color_target{};
    color_target.texture = target;
    color_target.load_op = SDL_GPU_LOADOP_LOAD;
    color_target.store_op = SDL_GPU_STOREOP_STORE;
    SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &color_target, 1, nullptr);
    SDL_BindGPUGraphicsPipeline(pass, s_gpu.clear_pipe);
    const ClearUbo ubo{static_cast<float>(target_w), static_cast<float>(target_h), 0.0F, 0.0F};
    SDL_PushGPUVertexUniformData(cmd, 0, &ubo, sizeof(ubo));
    const SDL_GPUBufferBinding vb{s_gpu.clear_vbuf, 0};
    SDL_BindGPUVertexBuffers(pass, 0, &vb, 1);
    SDL_DrawGPUPrimitives(pass, kClearQuadVertices, 1, 0, 0);
    SDL_EndGPURenderPass(pass);
}

void CopyTextureBounced(SDL_GPUCopyPass* copy, SDL_GPUTexture* target, SDL_GPUTexture* staging,
                        const SDL_Rect& src_r, int dst_x, int dst_y)
{
    const SDL_Rect dst_r{dst_x, dst_y, src_r.w, src_r.h};
    if (!RectsIntersect(src_r, dst_r))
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
        return;
    }
    for (int row = 0; row < src_r.h; ++row)
    {
        const SDL_GPUTextureLocation src{
            target, 0, 0, static_cast<Uint32>(src_r.x), static_cast<Uint32>(src_r.y + row), 0};
        const SDL_GPUTextureLocation bounce{
            staging, 0, 0, static_cast<Uint32>(src_r.x), static_cast<Uint32>(src_r.y + row), 0};
        const SDL_GPUTextureLocation dst{
            target, 0, 0, static_cast<Uint32>(dst_x), static_cast<Uint32>(dst_y + row), 0};
        SDL_CopyGPUTextureToTexture(copy, &src, &bounce, static_cast<Uint32>(src_r.w), 1, 1, false);
        SDL_CopyGPUTextureToTexture(copy, &bounce, &dst, static_cast<Uint32>(src_r.w), 1, 1, false);
    }
}

void PushBatchUniforms(SDL_GPUCommandBuffer* cmd, unsigned scale, float grid_x)
{
    constexpr float kHalf = 0.5F;
    const auto rscale = static_cast<float>(scale);
    const VertexUbo vubo{
        .draw_offset_x = static_cast<float>(s_gpu.draw_offset_x),
        .draw_offset_y = static_cast<float>(s_gpu.draw_offset_y),
        .half_pixel_x = kHalf / (rscale * grid_x),
        .half_pixel_y = kHalf / rscale,
        .target_width = static_cast<float>(kVramWidth),
        .target_height = static_cast<float>(kVramHeight),
    };
    SDL_PushGPUVertexUniformData(cmd, 0, &vubo, sizeof(vubo));

    const FragUbo fubo{
        .set_mask = s_gpu.set_mask ? 1U : 0U,
        .check_mask = s_gpu.check_mask ? 1U : 0U,
        .use_dst = (s_gpu.batch_has_semitrans || s_gpu.check_mask) ? 1U : 0U,
        .dither_scale = scale,
    };
    SDL_PushGPUFragmentUniformData(cmd, 0, &fubo, sizeof(fubo));
}

void DrawBatchToTarget(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* target, SDL_GPUTexture* dst_tex,
                       unsigned scale)
{
    const float grid_x =
        static_cast<float>(s_gpu.grid_dst_w) / static_cast<float>(s_gpu.grid_src_w);
    const auto rscale = static_cast<float>(scale);
    const SDL_GPUViewport viewport{
        .x = static_cast<float>(s_gpu.draw_offset_x) * rscale * (1.0F - grid_x),
        .y = 0.0F,
        .w = static_cast<float>(kVramWidth) * rscale * grid_x,
        .h = static_cast<float>(kVramHeight) * rscale,
        .min_depth = 0.0F,
        .max_depth = 1.0F,
    };
    const SDL_Rect scissor = ScaleRect(s_gpu.scissor, scale);
    SDL_GPUColorTargetInfo color_target{};
    color_target.texture = target;
    color_target.load_op = SDL_GPU_LOADOP_LOAD;
    color_target.store_op = SDL_GPU_STOREOP_STORE;

    SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &color_target, 1, nullptr);
    SDL_BindGPUGraphicsPipeline(pass, s_gpu.psx_pipe);
    SDL_SetGPUViewport(pass, &viewport);
    SDL_SetGPUScissor(pass, &scissor);

    const SDL_GPUBufferBinding vb{s_gpu.vbuf, 0};
    const SDL_GPUBufferBinding ib{s_gpu.ibuf, 0};
    SDL_BindGPUVertexBuffers(pass, 0, &vb, 1);
    SDL_BindGPUIndexBuffer(pass, &ib, SDL_GPU_INDEXELEMENTSIZE_16BIT);

    const std::array<SDL_GPUTextureSamplerBinding, 2> samplers = {{
        {s_gpu.vram_sample, s_gpu.sampler},
        {dst_tex, s_gpu.sampler},
    }};
    SDL_BindGPUFragmentSamplers(pass, 0, samplers.data(), static_cast<Uint32>(samplers.size()));
    PushBatchUniforms(cmd, scale, grid_x);
    SDL_DrawGPUIndexedPrimitives(pass, static_cast<Uint32>(s_gpu.index_count), 1, 0, 0, 0);
    SDL_EndGPURenderPass(pass);
}

bool ShouldDither()
{
    if (s_gpu.dither_force_on)
    {
        return true;
    }
    return s_gpu.dither_mode != PSYZ_DITHER_OFF && s_gpu.dither_flag;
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
    if (RectsIntersect(page, area))
    {
        return true;
    }
    if (bpp < 2)
    {
        const SDL_Rect pal{static_cast<int>(clut & kClutMaskX) * kClutUnitX,
                           static_cast<int>((clut >> kClutYShift) & kClutMaskY),
                           bpp != 0 ? kClut8Colors : kClut4Colors, 1};
        return RectsIntersect(pal, area);
    }
    return false;
}

SDL_Rect VerticesBounds(const GpuVertex* verts, std::size_t count)
{
    int min_x = verts[0].x + s_gpu.draw_offset_x;
    int max_x = min_x;
    int min_y = verts[0].y + s_gpu.draw_offset_y;
    int max_y = min_y;
    for (std::size_t i = 1; i < count; ++i)
    {
        const int vx = verts[i].x + s_gpu.draw_offset_x;
        const int vy = verts[i].y + s_gpu.draw_offset_y;
        min_x = std::min(min_x, vx);
        max_x = std::max(max_x, vx);
        min_y = std::min(min_y, vy);
        max_y = std::max(max_y, vy);
    }
    const SDL_Rect raw{min_x, min_y, max_x - min_x + 1, max_y - min_y + 1};
    SDL_Rect clipped{};
    if (!SDL_GetRectIntersection(&raw, &s_gpu.scissor, &clipped))
    {
        return {0, 0, 0, 0};
    }
    return clipped;
}

void FlushForHazard(bool is_textured, bool is_semi, std::uint16_t tpage, std::uint16_t clut,
                    const SDL_Rect& box, std::size_t need_verts, std::size_t need_indices)
{
    const bool overflow = s_gpu.vertex_count + need_verts > kMaxVertices ||
                          s_gpu.index_count + need_indices > kMaxIndices;
    const bool tex_hazard = is_textured && PrimSamplesRect(tpage, clut, s_gpu.pending_box);
    const bool blend_hazard =
        (is_semi || s_gpu.check_mask) && RectsIntersect(box, s_gpu.pending_box);
    if (overflow || tex_hazard || blend_hazard)
    {
        if (tex_hazard || blend_hazard)
        {
            ++s_gpu.frame_hazard_flushes;
        }
        Draw_FlushBuffer();
    }
}

void AppendVertices(const GpuVertex* verts, std::size_t n_verts, const std::uint16_t* idx,
                    std::size_t n_idx, bool is_textured, bool is_semi, const SDL_Rect& box)
{
    const auto base = static_cast<std::uint16_t>(s_gpu.vertex_count);
    for (std::size_t i = 0; i < n_verts; ++i)
    {
        s_gpu.vertices[s_gpu.vertex_count + i] = verts[i];
    }
    for (std::size_t i = 0; i < n_idx; ++i)
    {
        s_gpu.indices[s_gpu.index_count + i] = static_cast<std::uint16_t>(base + idx[i]);
    }
    s_gpu.vertex_count += n_verts;
    s_gpu.index_count += n_idx;
    s_gpu.batch_has_texture = s_gpu.batch_has_texture || is_textured;
    s_gpu.batch_has_semitrans = s_gpu.batch_has_semitrans || is_semi;
    s_gpu.pending_box = UnionRect(s_gpu.pending_box, box);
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
        verts[i].x = Sign11(static_cast<std::int16_t>(xy & kHalfWordMask));
        verts[i].y = Sign11(static_cast<std::int16_t>((xy >> kHalfWordShift) & kHalfWordMask));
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
    auto packed_tpage = static_cast<std::uint16_t>((tpage & kTpageMask) | kTpagePolygonBit);
    if (!flags.textured)
    {
        packed_tpage = static_cast<std::uint16_t>((s_gpu.cur_tpage & kTpageMask) |
                                                  kTpageNoTextureBit | kTpagePolygonBit);
    }
    if (ShouldDither() && (flags.gouraud || (flags.textured && flags.shade)))
    {
        packed_tpage = static_cast<std::uint16_t>(packed_tpage | kTpageDitherBit);
    }
    for (std::size_t i = 0; i < n_verts; ++i)
    {
        verts[i].clut = clut;
        verts[i].tpage = packed_tpage;
        verts[i].twin = s_gpu.cur_twin;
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
    std::uint16_t tpage = s_gpu.cur_tpage;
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
    FlushForHazard(flags.textured, flags.semi, tpage, clut, box, n_verts, n_idx);
    AppendVertices(verts.data(), n_verts, indices.data(), n_idx, flags.textured, flags.semi, box);
    return at;
}

std::int16_t AxisStep(bool active, int delta)
{
    if (!active)
    {
        return 0;
    }
    return delta >= 0 ? std::int16_t{1} : std::int16_t{-1};
}

void EmitLineSegment(std::int16_t x0, std::int16_t y0, std::int16_t x1, std::int16_t y1,
                     std::uint32_t c0, std::uint32_t c1, bool is_semi)
{
    const int dx = x1 - x0;
    const int dy = y1 - y0;
    const bool horiz = std::abs(dx) >= std::abs(dy);
    const std::int16_t ox = horiz ? std::int16_t{0} : std::int16_t{1};
    const std::int16_t oy = horiz ? std::int16_t{1} : std::int16_t{0};
    const std::int16_t ex = AxisStep(horiz, dx);
    const std::int16_t ey = AxisStep(!horiz, dy);

    auto lt = static_cast<std::uint16_t>((s_gpu.cur_tpage & kTpageMask) | kTpageNoTextureBit);
    if (ShouldDither())
    {
        lt = static_cast<std::uint16_t>(lt | kTpageDitherBit);
    }
    std::array<GpuVertex, kQuadVertices> q{};
    constexpr std::size_t kV3 = 3U;
    q[0].x = x0;
    q[0].y = y0;
    q[1].x = static_cast<std::int16_t>(x1 + ex);
    q[1].y = static_cast<std::int16_t>(y1 + ey);
    q[2].x = static_cast<std::int16_t>(x1 + ex + ox);
    q[2].y = static_cast<std::int16_t>(y1 + ey + oy);
    q[kV3].x = static_cast<std::int16_t>(x0 + ox);
    q[kV3].y = static_cast<std::int16_t>(y0 + oy);
    SetVertexColor(q[0], c0, true, is_semi);
    SetVertexColor(q[kV3], c0, true, is_semi);
    SetVertexColor(q[1], c1, true, is_semi);
    SetVertexColor(q[2], c1, true, is_semi);
    for (GpuVertex& v : q)
    {
        v.tpage = lt;
        v.twin = s_gpu.cur_twin;
    }
    const SDL_Rect box = VerticesBounds(q.data(), q.size());
    FlushForHazard(false, is_semi, s_gpu.cur_tpage, 0, box, kQuadVertices, kQuadIndices);
    constexpr std::array<std::uint16_t, kQuadIndices> kIdx = {0, 1, 2, 0, 2, 3};
    AppendVertices(q.data(), q.size(), kIdx.data(), kIdx.size(), false, is_semi, box);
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
        px[idx] = Sign11(static_cast<std::int16_t>(xy & kHalfWordMask));
        py[idx] = Sign11(static_cast<std::int16_t>((xy >> kHalfWordShift) & kHalfWordMask));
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

int DecodeTileSize(std::uint8_t code, const GpuPacketWord* packets, int& at, int& w, int& h)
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
    const int u0 = s_gpu.tex_flip_x ? (tile.tu + 1) : tile.tu;
    const int u1 = s_gpu.tex_flip_x ? (tile.tu + 1 - tile.w) : (tile.tu + tile.w);
    const int v0 = s_gpu.tex_flip_y ? (tile.tv + 1) : tile.tv;
    const int v1 = s_gpu.tex_flip_y ? (tile.tv + 1 - tile.h) : (tile.tv + tile.h);
    const auto u_min =
        static_cast<std::int16_t>(s_gpu.tex_flip_x ? (tile.tu - tile.w + 1) : tile.tu);
    const auto u_max =
        static_cast<std::int16_t>(s_gpu.tex_flip_x ? tile.tu : (tile.tu + tile.w - 1));
    const auto v_min =
        static_cast<std::int16_t>(s_gpu.tex_flip_y ? (tile.tv - tile.h + 1) : tile.tv);
    const auto v_max =
        static_cast<std::int16_t>(s_gpu.tex_flip_y ? tile.tv : (tile.tv + tile.h - 1));

    const std::uint16_t tpage =
        tile.textured
            ? static_cast<std::uint16_t>(s_gpu.cur_tpage & kTpageMask)
            : static_cast<std::uint16_t>((s_gpu.cur_tpage & kTpageMask) | kTpageNoTextureBit);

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
        q[i].twin = s_gpu.cur_twin;
        q[i].u_min = u_min;
        q[i].v_min = v_min;
        q[i].u_max = u_max;
        q[i].v_max = v_max;
        SetVertexColor(q[i], tile.color_word, tile.shade, tile.semi);
    }

    const SDL_Rect box = VerticesBounds(q.data(), q.size());
    FlushForHazard(tile.textured, tile.semi, s_gpu.cur_tpage, tile.clut, box, kQuadVertices,
                   kQuadIndices);
    constexpr std::array<std::uint16_t, kQuadIndices> kIdx = {0, 1, 2, 1, 3, 2};
    AppendVertices(q.data(), q.size(), kIdx.data(), kIdx.size(), tile.textured, tile.semi, box);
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
    tile.x = Sign11(static_cast<std::int16_t>(xy & kHalfWordMask));
    tile.y = Sign11(static_cast<std::int16_t>((xy >> kHalfWordShift) & kHalfWordMask));
    if (tile.textured && at < max_len)
    {
        const auto uv = static_cast<std::uint32_t>(packets[at++]);
        tile.tu = static_cast<int>(uv & kByteMask);
        tile.tv = static_cast<int>((uv >> kByteShift) & kByteMask);
        tile.clut = static_cast<std::uint16_t>(uv >> kHalfWordShift);
    }
    if (at <= max_len)
    {
        DecodeTileSize(code, packets, at, tile.w, tile.h);
    }
    if (tile.w > 0 && tile.h > 0)
    {
        EmitTileQuad(tile);
    }
    return at;
}

bool SetDriverVsync(bool enable)
{
    if (s_gpu.device == nullptr || !s_gpu.swapchain_ok)
    {
        return false;
    }
    SDL_GPUPresentMode mode = SDL_GPU_PRESENTMODE_VSYNC;
    if (!enable)
    {
        if (SDL_WindowSupportsGPUPresentMode(s_gpu.device, s_gpu.window,
                                             SDL_GPU_PRESENTMODE_IMMEDIATE))
        {
            mode = SDL_GPU_PRESENTMODE_IMMEDIATE;
        }
        else if (SDL_WindowSupportsGPUPresentMode(s_gpu.device, s_gpu.window,
                                                  SDL_GPU_PRESENTMODE_MAILBOX))
        {
            mode = SDL_GPU_PRESENTMODE_MAILBOX;
        }
    }
    if (static_cast<int>(mode) == s_gpu.applied_present_mode)
    {
        return enable;
    }
    if (!SDL_SetGPUSwapchainParameters(s_gpu.device, s_gpu.window, SDL_GPU_SWAPCHAINCOMPOSITION_SDR,
                                       mode))
    {
        return false;
    }
    s_gpu.applied_present_mode = static_cast<int>(mode);
    return enable;
}

void ConfigureVSync(double target_fps)
{
    if (s_gpu.vsync_mode == PSYZ_VSYNC_ON)
    {
        s_gpu.use_driver_vsync = SetDriverVsync(true);
        return;
    }
    if (s_gpu.vsync_mode == PSYZ_VSYNC_OFF || s_gpu.vsync_mode == PSYZ_VSYNC_LIMITLESS)
    {
        SetDriverVsync(false);
        s_gpu.use_driver_vsync = false;
        return;
    }
    SDL_DisplayID display_id = SDL_GetDisplayForWindow(s_gpu.window);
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
        s_gpu.use_driver_vsync = true;
        core::Log::Info("psyz", "detected {:.2f} Hz monitor, use driver VSync", detected);
    }
    else
    {
        SetDriverVsync(false);
        s_gpu.use_driver_vsync = false;
        core::Log::Info("psyz",
                        "detected {:.2f} Hz monitor but targeting {:.2f}, use frame limiter",
                        detected, target_fps);
    }
}

void UpdateTargetFramerate(double fps)
{
    s_gpu.target_fps = fps;
    s_gpu.target_frame_us = kMicrosPerSecond / fps;
    s_gpu.last_frame_time = SDL_GetPerformanceCounter();
    s_gpu.frame_deadline = s_gpu.last_frame_time;
    ConfigureVSync(fps);
}

void SetWindowSizeInPixels(int width, int height)
{
    if (s_gpu.window == nullptr)
    {
        return;
    }
    s_gpu.win_w = width;
    s_gpu.win_h = height;
    float density = SDL_GetWindowPixelDensity(s_gpu.window);
    if (density <= 0.0F)
    {
        density = 1.0F;
    }
    constexpr float kRoundHalf = 0.5F;
    SDL_SetWindowSize(s_gpu.window,
                      static_cast<int>((static_cast<float>(width) / density) + kRoundHalf),
                      static_cast<int>((static_cast<float>(height) / density) + kRoundHalf));
}

void SetFullscreenState(bool fullscreen)
{
    s_gpu.fullscreen = fullscreen;
    if (s_gpu.window == nullptr)
    {
        return;
    }
    if (!SDL_SetWindowFullscreen(s_gpu.window, s_gpu.fullscreen))
    {
        s_gpu.fullscreen = !s_gpu.fullscreen;
        return;
    }
    SDL_SyncWindow(s_gpu.window);
    SDL_GetWindowSizeInPixels(s_gpu.window, &s_gpu.win_w, &s_gpu.win_h);
}

bool SDLCALL OnAppEvent([[maybe_unused]] void* userdata, SDL_Event* event)
{
    if (event->type == SDL_EVENT_TERMINATING)
    {
        SDL_SetAtomicInt(&s_gpu.quit_requested, 1);
        Psyz_AudioPause();
    }
    else if (event->type == SDL_EVENT_WILL_ENTER_BACKGROUND ||
             event->type == SDL_EVENT_DID_ENTER_BACKGROUND)
    {
        if (SDL_GetAtomicInt(&s_gpu.in_background) == 0)
        {
            SDL_SetAtomicInt(&s_gpu.resume_audio, Psyz_AudioIsPaused() != 0 ? 0 : 1);
        }
        SDL_SetAtomicInt(&s_gpu.in_background, 1);
        Psyz_AudioPause();
    }
    else if (event->type == SDL_EVENT_DID_ENTER_FOREGROUND)
    {
        SDL_SetAtomicInt(&s_gpu.in_background, 0);
        SDL_SetAtomicInt(&s_gpu.timing_reset, 1);
        if (SDL_SetAtomicInt(&s_gpu.resume_audio, 0) != 0)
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
        release(s_gpu.device, handle);
        handle = nullptr;
    }
}

void ReleaseGpuResources()
{
    SDL_WaitForGPUIdle(s_gpu.device);
    for (SDL_GPUFence*& fence : s_gpu.frame_fences)
    {
        ReleaseHandle(fence, SDL_ReleaseGPUFence);
    }
    ReleaseHandle(s_gpu.readback_fence, SDL_ReleaseGPUFence);
    s_gpu.readback_count = 0;
    s_gpu.readback_used = 0;
    ReleaseHandle(s_gpu.psx_pipe, SDL_ReleaseGPUGraphicsPipeline);
    ReleaseHandle(s_gpu.clear_pipe, SDL_ReleaseGPUGraphicsPipeline);
    ReleaseHandle(s_gpu.present_tex, SDL_ReleaseGPUTexture);
    s_gpu.present_tex_w = 0;
    s_gpu.present_tex_h = 0;
    ReleaseHandle(s_gpu.rgb24_tex, SDL_ReleaseGPUTexture);
    s_gpu.rgb24_tex_w = 0;
    s_gpu.rgb24_tex_h = 0;
    ReleaseHandle(s_gpu.vram_1x, SDL_ReleaseGPUTexture);
    ReleaseHandle(s_gpu.vram_sample, SDL_ReleaseGPUTexture);
    ReleaseScaledTargets();
    ReleaseHandle(s_gpu.sampler, SDL_ReleaseGPUSampler);
    ReleaseHandle(s_gpu.vbuf, SDL_ReleaseGPUBuffer);
    ReleaseHandle(s_gpu.ibuf, SDL_ReleaseGPUBuffer);
    ReleaseHandle(s_gpu.clear_vbuf, SDL_ReleaseGPUBuffer);
    ReleaseHandle(s_gpu.vtx_transfer, SDL_ReleaseGPUTransferBuffer);
    ReleaseHandle(s_gpu.upload_transfer, SDL_ReleaseGPUTransferBuffer);
    ReleaseHandle(s_gpu.download_transfer, SDL_ReleaseGPUTransferBuffer);
    s_gpu.upload_used = 0;
    s_gpu.upload_needs_cycle = true;
    s_gpu.rgb24_shadow.clear();
    s_gpu.rgb24_shadow_valid = false;
}

void QuitPlatform()
{
    if (s_gpu.event_watch_installed)
    {
        SDL_RemoveEventWatch(OnAppEvent, nullptr);
        s_gpu.event_watch_installed = false;
    }
    if (s_gpu.overlay_destroy_cb != nullptr)
    {
        s_gpu.overlay_destroy_cb();
    }
    if (s_gpu.device != nullptr)
    {
        ReleaseGpuResources();
        if (s_gpu.swapchain_ok)
        {
            SDL_ReleaseWindowFromGPUDevice(s_gpu.device, s_gpu.window);
            s_gpu.swapchain_ok = false;
        }
        SDL_DestroyGPUDevice(s_gpu.device);
        s_gpu.device = nullptr;
    }
    if (s_gpu.window != nullptr)
    {
        SDL_DestroyWindow(s_gpu.window);
        s_gpu.window = nullptr;
        s_gpu.window_visible = false;
    }
    SDL_Quit();
    s_gpu.initialized = false;
    s_gpu.init_ok = false;
    s_gpu.applied_present_mode = -1;
}

void PollEvents()
{
    SDL_Event event{};
    while (SDL_PollEvent(&event))
    {
        if (s_gpu.overlay_event_cb != nullptr)
        {
            s_gpu.overlay_event_cb(&event);
        }
        switch (event.type)
        {
        case SDL_EVENT_QUIT:
            SDL_SetAtomicInt(&s_gpu.quit_requested, 1);
            break;
        case SDL_EVENT_WINDOW_RESIZED:
        case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
            SDL_GetWindowSizeInPixels(s_gpu.window, &s_gpu.win_w, &s_gpu.win_h);
            break;
        case SDL_EVENT_WINDOW_DISPLAY_CHANGED:
        case SDL_EVENT_DISPLAY_CURRENT_MODE_CHANGED:
            if (s_gpu.init_ok)
            {
                s_gpu.vsync_dirty = true;
            }
            break;
        case SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED:
            SetWindowSizeInPixels(s_gpu.win_w, s_gpu.win_h);
            break;
        case SDL_EVENT_KEY_DOWN:
            if (event.key.scancode == SDL_SCANCODE_F6 && !event.key.repeat)
            {
                s_gpu.debug_show_vram = !s_gpu.debug_show_vram;
            }
            break;
        default:
            break;
        }
    }
}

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

bool UploadTransferToTexture(SDL_GPUTexture* dst_tex, Uint32 offset, Uint32 pixels_per_row,
                             const SDL_Rect& dst_rect)
{
    SDL_GPUCommandBuffer* cmd = AcquireCmd();
    if (cmd == nullptr)
    {
        return false;
    }
    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    const SDL_GPUTextureTransferInfo src{s_gpu.upload_transfer, offset, pixels_per_row,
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
    Uint32 aligned = (s_gpu.upload_used + kUploadAlign - 1U) & ~(kUploadAlign - 1U);
    bool cycle = s_gpu.upload_needs_cycle;
    if (cycle || aligned + bytes > kVramBytes)
    {
        aligned = 0;
        cycle = true;
    }
    auto* base = static_cast<std::uint8_t*>(
        SDL_MapGPUTransferBuffer(s_gpu.device, s_gpu.upload_transfer, cycle));
    if (base == nullptr)
    {
        return nullptr;
    }
    s_gpu.upload_used = aligned + bytes;
    s_gpu.upload_needs_cycle = false;
    out_offset = aligned;
    return base + aligned;
}

void UpdateRgb24ShadowFill(const SDL_Rect& area, std::uint16_t word)
{
    if (!s_gpu.rgb24_shadow_valid || s_gpu.rgb24_shadow.size() != kVramPixels)
    {
        return;
    }
    for (int y = area.y; y < area.y + area.h; ++y)
    {
        auto* row = s_gpu.rgb24_shadow.data() + (static_cast<std::size_t>(y) * kVramWidth) + area.x;
        std::fill_n(row, area.w, word);
    }
}

void UpdateRgb24ShadowLoad(const RECT& rect, const SDL_Rect& area, const std::uint16_t* src)
{
    if (!s_gpu.rgb24_shadow_valid || s_gpu.rgb24_shadow.size() != kVramPixels)
    {
        return;
    }
    for (int row = 0; row < area.h; ++row)
    {
        const std::size_t dst_y = static_cast<std::size_t>(area.y) + static_cast<std::size_t>(row);
        const std::size_t src_y =
            static_cast<std::size_t>(area.y - rect.y) + static_cast<std::size_t>(row);
        const auto src_x = static_cast<std::size_t>(area.x - rect.x);
        std::memcpy(s_gpu.rgb24_shadow.data() + (dst_y * kVramWidth) + area.x,
                    src + (src_y * static_cast<std::size_t>(rect.w)) + src_x,
                    static_cast<std::size_t>(area.w) * sizeof(std::uint16_t));
    }
}

void UnpackRgb24ShadowToRgba(std::uint8_t* dst)
{
    const auto width_u = static_cast<std::size_t>(s_gpu.disp_w);
    const auto height_u = static_cast<std::size_t>(s_gpu.disp_h);
    std::memset(dst, 0, width_u * height_u * kRgbaBytesPerPixel);
    if (s_gpu.disp_x < 0 || s_gpu.disp_x >= kVramWidth || s_gpu.disp_y >= kVramHeight ||
        s_gpu.disp_y <= -s_gpu.disp_h)
    {
        return;
    }
    const int words =
        std::min(((s_gpu.disp_w * kRgb24BytesPerPixel) + 1) / 2, kVramWidth - s_gpu.disp_x);
    const int first = s_gpu.disp_y < 0 ? -s_gpu.disp_y : 0;
    const int last = std::min(s_gpu.disp_h, kVramHeight - s_gpu.disp_y);
    const std::size_t row_bytes =
        std::min(static_cast<std::size_t>(words) * 2U, width_u * kRgb24BytesPerPixel);
    for (int row = first; row < last; ++row)
    {
        const auto* src_words = s_gpu.rgb24_shadow.data() +
                                (static_cast<std::size_t>(s_gpu.disp_y + row) * kVramWidth) +
                                s_gpu.disp_x;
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

bool StageRgb24Fallback(std::size_t count, Uint32 bytes, Uint32& offset)
{
    unsigned char* rgb = AllocRgb24Region(s_gpu.disp_x, s_gpu.disp_y, s_gpu.disp_w, s_gpu.disp_h);
    if (rgb == nullptr)
    {
        return false;
    }
    auto* mapped = MapUploadTransfer(bytes, offset);
    if (mapped == nullptr)
    {
        std::free(rgb);
        return false;
    }
    for (std::size_t i = 0; i < count; ++i)
    {
        std::memcpy(mapped + (i * kRgbaBytesPerPixel), rgb + (i * kRgb24BytesPerPixel),
                    kRgb24BytesPerPixel);
        mapped[(i * kRgbaBytesPerPixel) + kAlphaChannel] = kOpaqueAlpha;
    }
    std::free(rgb);
    SDL_UnmapGPUTransferBuffer(s_gpu.device, s_gpu.upload_transfer);
    return true;
}

bool StageRgb24Pixels(Uint32& offset)
{
    const std::size_t count =
        static_cast<std::size_t>(s_gpu.disp_w) * static_cast<std::size_t>(s_gpu.disp_h);
    const auto bytes = static_cast<Uint32>(count * kRgbaBytesPerPixel);
    if (!s_gpu.rgb24_shadow_valid || s_gpu.rgb24_shadow.size() != kVramPixels)
    {
        return StageRgb24Fallback(count, bytes, offset);
    }
    auto* mapped = MapUploadTransfer(bytes, offset);
    if (mapped == nullptr)
    {
        return false;
    }
    UnpackRgb24ShadowToRgba(mapped);
    SDL_UnmapGPUTransferBuffer(s_gpu.device, s_gpu.upload_transfer);
    return true;
}

void EnsureRgb24Texture(unsigned w, unsigned h)
{
    if (s_gpu.rgb24_tex != nullptr && s_gpu.rgb24_tex_w == w && s_gpu.rgb24_tex_h == h)
    {
        return;
    }
    if (s_gpu.rgb24_tex != nullptr)
    {
        SubmitCmdAndWait();
        SDL_WaitForGPUIdle(s_gpu.device);
        SDL_ReleaseGPUTexture(s_gpu.device, s_gpu.rgb24_tex);
        s_gpu.rgb24_tex = nullptr;
    }
    s_gpu.rgb24_tex = CreateVramTexture(w, h, SDL_GPU_TEXTUREUSAGE_SAMPLER);
    s_gpu.rgb24_tex_w = s_gpu.rgb24_tex != nullptr ? w : 0U;
    s_gpu.rgb24_tex_h = s_gpu.rgb24_tex != nullptr ? h : 0U;
    s_gpu.rgb24_dirty = true;
}

void EnsurePresentTexture(unsigned w, unsigned h)
{
    if (w == 0U || h == 0U ||
        (s_gpu.present_tex != nullptr && s_gpu.present_tex_w == w && s_gpu.present_tex_h == h))
    {
        return;
    }
    if (s_gpu.present_tex != nullptr)
    {
        SubmitCmdAndWait();
        SDL_WaitForGPUIdle(s_gpu.device);
        SDL_ReleaseGPUTexture(s_gpu.device, s_gpu.present_tex);
        s_gpu.present_tex = nullptr;
    }
    s_gpu.present_tex = CreateVramTexture(w, h, SDL_GPU_TEXTUREUSAGE_SAMPLER);
    s_gpu.present_tex_w = s_gpu.present_tex != nullptr ? w : 0U;
    s_gpu.present_tex_h = s_gpu.present_tex != nullptr ? h : 0U;
}

void ApplyPendingDisplaySettings()
{
    if (s_gpu.device == nullptr || !s_gpu.init_ok ||
        (!s_gpu.fullscreen_dirty && !s_gpu.vsync_dirty))
    {
        return;
    }
    Draw_FlushBuffer();
    SubmitCmdAndWait();
    SDL_WaitForGPUIdle(s_gpu.device);
    if (s_gpu.fullscreen_dirty)
    {
        s_gpu.fullscreen_dirty = false;
        if (s_gpu.pending_fullscreen != s_gpu.fullscreen)
        {
            SetFullscreenState(s_gpu.pending_fullscreen);
        }
    }
    if (s_gpu.vsync_dirty)
    {
        s_gpu.vsync_dirty = false;
        s_gpu.vsync_mode = s_gpu.pending_vsync_mode;
        ConfigureVSync(s_gpu.target_fps);
    }
}

SDL_GPUTexture* PrepareRgb24()
{
    const auto w = static_cast<unsigned>(std::max(1, s_gpu.disp_w));
    const auto h = static_cast<unsigned>(std::max(1, s_gpu.disp_h));
    EnsureRgb24Texture(w, h);
    if (s_gpu.rgb24_tex != nullptr && !s_gpu.rgb24_dirty)
    {
        return s_gpu.rgb24_tex;
    }
    Uint32 offset = 0;
    if (s_gpu.rgb24_tex == nullptr || !StageRgb24Pixels(offset))
    {
        return nullptr;
    }
    const SDL_Rect dst{0, 0, s_gpu.disp_w, s_gpu.disp_h};
    if (!UploadTransferToTexture(s_gpu.rgb24_tex, offset, static_cast<Uint32>(s_gpu.disp_w), dst))
    {
        return nullptr;
    }
    s_gpu.rgb24_dirty = false;
    return s_gpu.rgb24_tex;
}

SDL_GPUTexture* StagePresentCrop(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* src_tex,
                                 const SDL_Rect& src_rect, unsigned scale, SDL_Rect& out_rect)
{
    const int tex_w = kVramWidth * static_cast<int>(scale);
    const int tex_h = kVramHeight * static_cast<int>(scale);
    if (s_gpu.present_tex == nullptr || src_rect.x < 0 || src_rect.y < 0 ||
        src_rect.x + src_rect.w > tex_w || src_rect.y + src_rect.h > tex_h ||
        std::cmp_not_equal(src_rect.w, s_gpu.present_tex_w) ||
        std::cmp_not_equal(src_rect.h, s_gpu.present_tex_h))
    {
        out_rect = src_rect;
        return src_tex;
    }
    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    const SDL_GPUTextureLocation src{
        src_tex, 0, 0, static_cast<Uint32>(src_rect.x), static_cast<Uint32>(src_rect.y), 0};
    const SDL_GPUTextureLocation dst{s_gpu.present_tex, 0, 0, 0, 0, 0};
    SDL_CopyGPUTextureToTexture(copy, &src, &dst, static_cast<Uint32>(src_rect.w),
                                static_cast<Uint32>(src_rect.h), 1, false);
    SDL_EndGPUCopyPass(copy);
    out_rect = {0, 0, src_rect.w, src_rect.h};
    return s_gpu.present_tex;
}

void BlitDisplayToSwapchain(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* swapchain, Uint32 sc_w,
                            Uint32 sc_h, SDL_GPUTexture* rgb24)
{
    const unsigned n = (rgb24 != nullptr) ? 1U : s_gpu.internal_res;
    SDL_GPUTexture* default_tex = (n > 1U) ? s_gpu.display_nx : s_gpu.vram_1x;
    SDL_GPUTexture* src_tex = (rgb24 != nullptr) ? rgb24 : default_tex;
    const int scale = static_cast<int>(n);
    SDL_Rect src_rect{
        rgb24 != nullptr ? 0 : s_gpu.disp_x * scale,
        rgb24 != nullptr ? 0 : s_gpu.disp_y * scale,
        s_gpu.disp_w * scale,
        s_gpu.disp_h * scale,
    };
    float aspect =
        s_gpu.aspect_mode == PSYZ_ASPECT_DISPLAY
            ? (kAspectFourThirds * (static_cast<float>(s_gpu.disp_horiz) / kBaseHorizRange))
            : (static_cast<float>(s_gpu.disp_w) / static_cast<float>(std::max(1, s_gpu.disp_h)));
    if (s_gpu.debug_show_vram)
    {
        src_rect = {0, 0, kVramWidth * scale, kVramHeight * scale};
        aspect = static_cast<float>(kVramWidth) / static_cast<float>(kVramHeight);
    }
    else if (rgb24 == nullptr)
    {
        src_tex = StagePresentCrop(cmd, src_tex, src_rect, n, src_rect);
    }
    const SDL_Rect dst_rect =
        (s_gpu.aspect_fill && !s_gpu.debug_show_vram)
            ? SDL_Rect{0, 0, static_cast<int>(sc_w), static_cast<int>(sc_h)}
            : FitToWindow(aspect, static_cast<int>(sc_w), static_cast<int>(sc_h));
    BlitTexture(src_tex, src_rect, swapchain, dst_rect, true, s_gpu.present_linear);
}

void RenderSwapchainOverlay(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* swapchain)
{
    if (s_gpu.overlay_prepare_cb != nullptr)
    {
        s_gpu.overlay_prepare_cb(cmd);
    }
    if (s_gpu.overlay_render_cb != nullptr)
    {
        SDL_GPUColorTargetInfo target{};
        target.texture = swapchain;
        target.load_op = SDL_GPU_LOADOP_LOAD;
        target.store_op = SDL_GPU_STOREOP_STORE;
        SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &target, 1, nullptr);
        s_gpu.overlay_render_cb(cmd, pass);
        SDL_EndGPURenderPass(pass);
    }
}

void PresentToSwapchain(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* swapchain, Uint32 sc_w,
                        Uint32 sc_h, SDL_GPUTexture* rgb24)
{
    if (!s_gpu.disp_on)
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
    if (s_gpu.overlay_frame_cb != nullptr)
    {
        s_gpu.overlay_frame_cb();
        ApplyPendingInternalRes();
        ApplyPendingDisplaySettings();
    }
    SDL_GPUTexture* rgb24 =
        (s_gpu.disp_on && s_gpu.display_rgb24 && !s_gpu.debug_show_vram) ? PrepareRgb24() : nullptr;
    if (s_gpu.disp_on && !s_gpu.debug_show_vram && rgb24 == nullptr && s_gpu.disp_w > 0 &&
        s_gpu.disp_h > 0)
    {
        EnsurePresentTexture(static_cast<unsigned>(s_gpu.disp_w) * s_gpu.internal_res,
                             static_cast<unsigned>(s_gpu.disp_h) * s_gpu.internal_res);
    }
    return rgb24;
}

void PresentFrame()
{
    if (s_gpu.window == nullptr && !InitPlatform())
    {
        return;
    }
    if (SDL_GetAtomicInt(&s_gpu.in_background) != 0)
    {
        s_gpu.finish_time = SDL_GetPerformanceCounter();
        return;
    }
    SDL_GPUTexture* rgb24 = PrepareFrameTargets();
    SDL_GPUCommandBuffer* cmd = AcquireCmd();
    if (cmd == nullptr)
    {
        return;
    }
    if (s_gpu.swapchain_ok)
    {
        SDL_GPUTexture* swapchain = nullptr;
        Uint32 sc_w = 0;
        Uint32 sc_h = 0;
        if (SDL_WaitAndAcquireGPUSwapchainTexture(cmd, s_gpu.window, &swapchain, &sc_w, &sc_h) &&
            swapchain != nullptr)
        {
            PresentToSwapchain(cmd, swapchain, sc_w, sc_h, rgb24);
        }
    }
    s_gpu.last_batches = s_gpu.frame_batches;
    s_gpu.last_triangles = s_gpu.frame_triangles;
    s_gpu.last_hazard_flushes = s_gpu.frame_hazard_flushes;
    s_gpu.frame_batches = 0;
    s_gpu.frame_triangles = 0;
    s_gpu.frame_hazard_flushes = 0;
    s_gpu.finish_time = SDL_GetPerformanceCounter();
    SubmitFrame();
}

void PaceOneVBlank()
{
    if (s_gpu.perf_freq == 0)
    {
        return;
    }
    const double target_us = s_gpu.target_frame_us;
    if (!s_gpu.use_driver_vsync && s_gpu.vsync_mode != PSYZ_VSYNC_LIMITLESS)
    {
        const std::uint64_t now = SDL_GetPerformanceCounter();
        const auto period = static_cast<std::uint64_t>(
            target_us * static_cast<double>(s_gpu.perf_freq) / kMicrosPerSecond);
        s_gpu.frame_deadline += period;
        if (now > s_gpu.frame_deadline + period)
        {
            s_gpu.frame_deadline = now;
        }
        else if (now < s_gpu.frame_deadline)
        {
            SDL_DelayPrecise(SDL_NS_PER_SECOND * (s_gpu.frame_deadline - now) / s_gpu.perf_freq);
        }
    }
    const std::uint64_t end = SDL_GetPerformanceCounter();
    const auto to_us = [](std::uint64_t a, std::uint64_t b)
    {
        return static_cast<double>(b - a) * kMicrosPerSecond / static_cast<double>(s_gpu.perf_freq);
    };
    s_gpu.stats.last_frame_time_us = to_us(s_gpu.last_frame_time, end);
    s_gpu.stats.last_draw_time_us = to_us(s_gpu.last_frame_time, s_gpu.finish_time);
    s_gpu.stats.target_frame_time_us = target_us;
    ++s_gpu.stats.total_frames;
    s_gpu.stats.using_driver_vsync = s_gpu.use_driver_vsync;
    s_gpu.last_frame_time = end;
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
    SDL_GPUTransferBuffer* buf = s_gpu.download_transfer;
    if (bytes > kVramBytes)
    {
        const SDL_GPUTransferBufferCreateInfo info{SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD, bytes, 0};
        buf = SDL_CreateGPUTransferBuffer(s_gpu.device, &info);
        if (buf == nullptr)
        {
            return false;
        }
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

    const void* mapped = SDL_MapGPUTransferBuffer(s_gpu.device, buf, false);
    if (mapped != nullptr)
    {
        std::memcpy(out, mapped, bytes);
        SDL_UnmapGPUTransferBuffer(s_gpu.device, buf);
    }
    if (buf != s_gpu.download_transfer)
    {
        SDL_ReleaseGPUTransferBuffer(s_gpu.device, buf);
    }
    return mapped != nullptr;
}

unsigned char* AllocRgb888Region(SDL_GPUTexture* tex, int x, int y, int w, int h)
{
    if (s_gpu.device == nullptr || tex == nullptr || w <= 0 || h <= 0)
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
    for (std::size_t i = 0; i < pixels; ++i)
    {
        out[i * kRgb24BytesPerPixel] = rgba[i * kRgbaBytesPerPixel];
        out[(i * kRgb24BytesPerPixel) + 1] = rgba[(i * kRgbaBytesPerPixel) + 1];
        out[(i * kRgb24BytesPerPixel) + 2] = rgba[(i * kRgbaBytesPerPixel) + 2];
    }
    return out;
}

void HandleRgb24ModeTransition(bool prev_rgb24)
{
    if (!prev_rgb24 && s_gpu.display_rgb24)
    {
        s_gpu.rgb24_shadow.assign(kVramPixels, 0U);
        s_gpu.rgb24_shadow_valid = true;
    }
    else if (prev_rgb24 && !s_gpu.display_rgb24)
    {
        s_gpu.rgb24_shadow_valid = false;
        if (s_gpu.internal_res > 1U && s_gpu.display_nx != nullptr && s_gpu.vram_1x != nullptr)
        {
            const SDL_Rect full{0, 0, kVramWidth, kVramHeight};
            BlitTexture(s_gpu.vram_1x, full, s_gpu.display_nx, ScaleRect(full, s_gpu.internal_res),
                        false);
        }
    }
}

void ApplyDisplayPendingChanges()
{
    if (s_gpu.window == nullptr && !InitPlatform())
    {
        return;
    }
    ApplyPendingInternalRes();
    if (s_gpu.cur_disp_w != s_gpu.disp_w || s_gpu.cur_disp_h != s_gpu.disp_h ||
        !s_gpu.window_visible)
    {
        if (!s_gpu.window_visible)
        {
            SetWindowSizeInPixels(kDefaultWindowWidth, kDefaultWindowHeight);
        }
        s_gpu.cur_disp_w = s_gpu.disp_w;
        s_gpu.cur_disp_h = s_gpu.disp_h;
    }
    if (!s_gpu.window_visible)
    {
        SDL_ShowWindow(s_gpu.window);
        s_gpu.window_visible = true;
    }
}

void UpdateScissor()
{
    const int width = s_gpu.area_end_x - s_gpu.area_start_x + 1;
    const int height = s_gpu.area_end_y - s_gpu.area_start_y + 1;
    if (width <= 0 || height <= 0)
    {
        return;
    }
    if (s_gpu.window == nullptr && !InitPlatform())
    {
        return;
    }
    Draw_FlushBuffer();
    s_gpu.scissor = {s_gpu.area_start_x, s_gpu.area_start_y, width, height};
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
    s_gpu.device = SDL_CreateGPUDevice(formats, debug_mode, nullptr);
    if (s_gpu.device == nullptr)
    {
        core::Log::Error("psyz", "SDL_CreateGPUDevice: {}", SDL_GetError());
        return false;
    }
    core::Log::Info("psyz", "SDL_GPU with driver {}", SDL_GetGPUDeviceDriver(s_gpu.device));

    s_gpu.window =
        SDL_CreateWindow(s_gpu.title.data(), kDefaultWindowWidth, kDefaultWindowHeight,
                         SDL_WINDOW_HIDDEN | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
    if (s_gpu.window == nullptr)
    {
        core::Log::Error("psyz", "SDL_CreateWindow: {}", SDL_GetError());
        return false;
    }
    s_gpu.swapchain_ok = SDL_ClaimWindowForGPUDevice(s_gpu.device, s_gpu.window);
    if (!s_gpu.swapchain_ok)
    {
        core::Log::Warn("psyz", "no swapchain, presentation disabled: {}", SDL_GetError());
    }
    return true;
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

bool UploadBatchGeometry(SDL_GPUCommandBuffer* cmd, bool needs_dst)
{
    auto* mapped = static_cast<std::uint8_t*>(
        SDL_MapGPUTransferBuffer(s_gpu.device, s_gpu.vtx_transfer, true));
    if (mapped == nullptr)
    {
        return false;
    }
    const auto vtx_bytes = static_cast<Uint32>(s_gpu.vertex_count * sizeof(GpuVertex));
    const auto idx_bytes = static_cast<Uint32>(s_gpu.index_count * sizeof(std::uint16_t));
    const auto idx_off = static_cast<Uint32>(kMaxVertices * sizeof(GpuVertex));
    std::memcpy(mapped, s_gpu.vertices.data(), vtx_bytes);
    std::memcpy(mapped + idx_off, s_gpu.indices.data(), idx_bytes);
    SDL_UnmapGPUTransferBuffer(s_gpu.device, s_gpu.vtx_transfer);

    SDL_Rect copy_1x = s_gpu.batch_has_texture ? s_gpu.vram_dirty : SDL_Rect{0, 0, 0, 0};
    const SDL_Rect dst_box = ClampToVram(s_gpu.pending_box);
    if (needs_dst)
    {
        copy_1x = UnionRect(copy_1x, dst_box);
    }

    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    const SDL_GPUTransferBufferLocation vsrc{s_gpu.vtx_transfer, 0};
    const SDL_GPUBufferRegion vdst{s_gpu.vbuf, 0, vtx_bytes};
    SDL_UploadToGPUBuffer(copy, &vsrc, &vdst, true);
    const SDL_GPUTransferBufferLocation isrc{s_gpu.vtx_transfer, idx_off};
    const SDL_GPUBufferRegion idst{s_gpu.ibuf, 0, idx_bytes};
    SDL_UploadToGPUBuffer(copy, &isrc, &idst, true);
    CopyTextureRegion(copy, s_gpu.vram_1x, s_gpu.vram_sample, copy_1x);
    if (copy_1x.w > 0 && copy_1x.h > 0 && s_gpu.batch_has_texture)
    {
        s_gpu.vram_dirty = {0, 0, 0, 0};
    }
    if (needs_dst && s_gpu.internal_res > 1U && s_gpu.display_nx != nullptr &&
        s_gpu.dst_nx != nullptr)
    {
        CopyTextureRegion(copy, s_gpu.display_nx, s_gpu.dst_nx,
                          ScaleRect(dst_box, s_gpu.internal_res));
    }
    SDL_EndGPUCopyPass(copy);
    return true;
}

}

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    bool InitPlatform(void)
    {
        if (s_gpu.initialized)
        {
            return s_gpu.init_ok;
        }
        s_gpu.initialized = true;
        if (!CreateDeviceAndWindow() || !CreateBuffersAndTextures() || !CreatePipelines())
        {
            return false;
        }
#ifdef __linux__
        prctl(PR_SET_TIMERSLACK, 1);
#endif
        s_gpu.perf_freq = SDL_GetPerformanceFrequency();
        s_gpu.last_frame_time = SDL_GetPerformanceCounter();
        s_gpu.finish_time = s_gpu.last_frame_time;
        s_gpu.event_watch_installed = SDL_AddEventWatch(OnAppEvent, nullptr);
        s_gpu.vsync_mode = s_gpu.pending_vsync_mode;
        s_gpu.vsync_dirty = false;
        UpdateTargetFramerate(kNtscFps);
        s_gpu.init_ok = true;
        if (s_gpu.overlay_init_cb != nullptr)
        {
            s_gpu.overlay_init_cb(s_gpu.window, s_gpu.device);
        }
        if (s_gpu.pending_fullscreen || s_gpu.fullscreen)
        {
            s_gpu.fullscreen_dirty = false;
            SetFullscreenState(true);
        }
        return true;
    }

    void ResetPlatform(void)
    {
        s_gpu.cur_tpage = 0;
        s_gpu.internal_res = 1U;
        s_gpu.pending_internal_res = 1U;
        QuitPlatform();
    }

    void Psyz_SetTitle(const char* str)
    {
        std::strncpy(s_gpu.title.data(), str, s_gpu.title.size() - 1);
        s_gpu.title.back() = '\0';
        if (s_gpu.window != nullptr)
        {
            SDL_SetWindowTitle(s_gpu.window, s_gpu.title.data());
        }
    }

    int Psyz_QuitRequested(void)
    {
        return SDL_GetAtomicInt(&s_gpu.quit_requested) != 0 ? 1 : 0;
    }

    int Psyz_VideoVSync(int mode)
    {
        if (SDL_GetAtomicInt(&s_gpu.timing_reset) != 0)
        {
            SDL_SetAtomicInt(&s_gpu.timing_reset, 0);
            s_gpu.last_frame_time = SDL_GetPerformanceCounter();
            s_gpu.frame_deadline = s_gpu.last_frame_time;
            s_gpu.finish_time = s_gpu.last_frame_time;
            if (s_gpu.init_ok)
            {
                ConfigureVSync(s_gpu.target_fps);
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
        return s_gpu.internal_res;
    }

    int Psyz_VideoSetInternalResolution(unsigned multiplier)
    {
        if (multiplier > PSYZ_INTERNAL_RES_MAX)
        {
            return -1;
        }
        s_gpu.pending_internal_res = multiplier;
        return 0;
    }

    unsigned char* Psyz_VideoAllocVramDump(int* w, int* h)
    {
        Draw_FlushBuffer();
        *w = kVramWidth;
        *h = kVramHeight;
        return AllocRgb888Region(s_gpu.vram_1x, 0, 0, kVramWidth, kVramHeight);
    }

    unsigned char* Psyz_VideoAllocCapturedFrame(int* w, int* h)
    {
        Draw_FlushBuffer();
        if (s_gpu.display_rgb24)
        {
            *w = s_gpu.disp_w;
            *h = s_gpu.disp_h;
            return AllocRgb24Region(s_gpu.disp_x, s_gpu.disp_y, *w, *h);
        }
        const unsigned n = s_gpu.internal_res;
        *w = s_gpu.disp_w * static_cast<int>(n);
        *h = s_gpu.disp_h * static_cast<int>(n);
        SDL_GPUTexture* src = n > 1U ? s_gpu.display_nx : s_gpu.vram_1x;
        return AllocRgb888Region(src, s_gpu.disp_x * static_cast<int>(n),
                                 s_gpu.disp_y * static_cast<int>(n), *w, *h);
    }

    int Psyz_VideoSetAspectMode(PsyzAspectMode mode)
    {
        if (mode != PSYZ_ASPECT_DISPLAY && mode != PSYZ_ASPECT_SQUARE)
        {
            return -1;
        }
        s_gpu.aspect_mode = mode;
        return 0;
    }

    PsyzAspectMode Psyz_VideoGetAspectMode(void)
    {
        return s_gpu.aspect_mode;
    }

    PsyzSize Psyz_VideoGetDisplaySize(void)
    {
        if (s_gpu.window == nullptr)
        {
            InitPlatform();
        }
        if (s_gpu.simulated_display.w > 0 && s_gpu.simulated_display.h > 0)
        {
            return s_gpu.simulated_display;
        }
        PsyzSize out{0, 0};
        if (s_gpu.window != nullptr)
        {
            SDL_GetWindowSizeInPixels(s_gpu.window, &out.w, &out.h);
        }
        return out;
    }

    int Psyz_VideoSimulateDisplay(PsyzSize size)
    {
        if (size.w < 0 || size.h < 0 || (size.w == 0) != (size.h == 0))
        {
            return -1;
        }
        s_gpu.simulated_display = size;
        return 0;
    }

    int Psyz_VideoSetResolution(PsyzSize size)
    {
        s_gpu.res_request = size;
        return 0;
    }

    int Psyz_VideoSetAnchor(PsyzAnchor anchor)
    {
        s_gpu.anchor = anchor;
        return 0;
    }

    PsyzAnchor Psyz_VideoGetAnchor(void)
    {
        return s_gpu.anchor;
    }

    PsyzRect Psyz_VideoGetDrawArea(void)
    {
        return {0, 0, s_gpu.disp_w, s_gpu.disp_h};
    }

    int Psyz_VideoSetVsyncMode(PsyzVsyncMode mode)
    {
        if (mode == s_gpu.pending_vsync_mode && !s_gpu.vsync_dirty)
        {
            return 0;
        }
        s_gpu.pending_vsync_mode = mode;
        s_gpu.vsync_dirty = true;
        return 0;
    }

    PsyzVsyncMode Psyz_VideoGetVsyncMode(void)
    {
        return s_gpu.pending_vsync_mode;
    }

    int Psyz_VideoSetDitheringMode(PsyzDitherMode mode)
    {
        if (mode != PSYZ_DITHER_AUTO && mode != PSYZ_DITHER_OFF)
        {
            return -1;
        }
        if (s_gpu.dither_mode != mode)
        {
            Draw_FlushBuffer();
            s_gpu.dither_mode = mode;
        }
        return 0;
    }

    PsyzDitherMode Psyz_VideoGetDitheringMode(void)
    {
        return s_gpu.dither_mode;
    }

    int Psyz_VideoStats(PsyzVideoStats* stats)
    {
        if (stats == nullptr || !s_gpu.init_ok)
        {
            return -1;
        }
        *stats = s_gpu.stats;
        return 0;
    }

    PsyzOverlayInitCB_SDL3GPU Psyz_OverlayInit_SDL3GPU(PsyzOverlayInitCB_SDL3GPU cb)
    {
        PsyzOverlayInitCB_SDL3GPU prev = s_gpu.overlay_init_cb;
        s_gpu.overlay_init_cb = cb;
        return prev;
    }

    PsyzOverlayRenderCB_SDL3GPU Psyz_OverlayRender_SDL3GPU(PsyzOverlayRenderCB_SDL3GPU cb)
    {
        PsyzOverlayRenderCB_SDL3GPU prev = s_gpu.overlay_render_cb;
        s_gpu.overlay_render_cb = cb;
        return prev;
    }

    PsyzOverlayEventCB_SDL3 Psyz_OverlayEvent_SDL3(PsyzOverlayEventCB_SDL3 cb)
    {
        PsyzOverlayEventCB_SDL3 prev = s_gpu.overlay_event_cb;
        s_gpu.overlay_event_cb = cb;
        return prev;
    }

    PsyzOverlayFrameCB Psyz_OverlayFrameCB(PsyzOverlayFrameCB cb)
    {
        PsyzOverlayFrameCB prev = s_gpu.overlay_frame_cb;
        s_gpu.overlay_frame_cb = cb;
        return prev;
    }

    PsyzOverlayDestroyCB Psyz_OverlayDestroyCB(PsyzOverlayDestroyCB cb)
    {
        PsyzOverlayDestroyCB prev = s_gpu.overlay_destroy_cb;
        s_gpu.overlay_destroy_cb = cb;
        return prev;
    }

    void Draw_Reset(void)
    {
        Draw_FlushBuffer();
        s_gpu.cur_tpage = 0;
        s_gpu.cur_twin = kDefaultTwin;
        s_gpu.tex_flip_x = false;
        s_gpu.tex_flip_y = false;
        s_gpu.dither_flag = false;
        s_gpu.set_mask = false;
        s_gpu.check_mask = false;
    }

    void Draw_DisplayEnable(unsigned int on)
    {
        s_gpu.disp_on = on != 0;
        if (s_gpu.disp_on)
        {
            ApplyDisplayPendingChanges();
        }
    }

    void Draw_DisplayArea(unsigned int x, unsigned int y)
    {
        if (std::cmp_not_equal(s_gpu.disp_x, x) || std::cmp_not_equal(s_gpu.disp_y, y))
        {
            s_gpu.rgb24_dirty = true;
        }
        s_gpu.disp_x = static_cast<int>(x);
        s_gpu.disp_y = static_cast<int>(y);
        Draw_FlushBuffer();
        ApplyDisplayPendingChanges();
    }

    void Draw_DisplayHorizontalRange(unsigned int start, unsigned int end)
    {
        s_gpu.disp_horiz = static_cast<int>(end - start) / kHorizRangeDivisor;
        ApplyDisplayPendingChanges();
    }

    void Draw_DisplayVerticalRange(unsigned int start, unsigned int end)
    {
        (void)start;
        (void)end;
    }

    void Draw_SetDisplayMode(DisplayMode* mode)
    {
        const bool prev_rgb24 = s_gpu.display_rgb24;
        const int prev_w = s_gpu.disp_w;
        const int prev_h = s_gpu.disp_h;
        s_gpu.display_rgb24 = mode->rgb24 != 0;
        constexpr std::array<int, 4> kWidths = {
            static_cast<int>(kDefaultDisplayWidth),
            static_cast<int>(kWidth320),
            static_cast<int>(kWidth512),
            static_cast<int>(kWidth640),
        };
        s_gpu.disp_w = mode->horizontal_resolution_384 != 0
                           ? static_cast<int>(kWidth384)
                           : kWidths[mode->horizontal_resolution & kTwoBitMask];
        s_gpu.disp_h = mode->vertical_resolution != 0 ? static_cast<int>(kHeight480)
                                                      : static_cast<int>(kDefaultDisplayHeight);
        if (prev_rgb24 != s_gpu.display_rgb24 || prev_w != s_gpu.disp_w || prev_h != s_gpu.disp_h)
        {
            s_gpu.rgb24_dirty = true;
        }
        HandleRgb24ModeTransition(prev_rgb24);
        ApplyDisplayPendingChanges();
        const double fps = mode->pal != 0 ? kPalFps : kNtscFps;
        if (fps != s_gpu.target_fps)
        {
            UpdateTargetFramerate(fps);
        }
    }

    void Draw_SetTexpageMode(ParamDrawTexpageMode* p)
    {
        std::uint16_t mode = 0;
        std::memcpy(&mode, p, sizeof(mode));
        const bool next_dither = (mode & kTpageDitherFlag) != 0;
        if (next_dither != s_gpu.dither_flag)
        {
            Draw_FlushBuffer();
            s_gpu.dither_flag = next_dither;
        }
        s_gpu.cur_tpage = static_cast<std::uint16_t>(mode & kTpageMask);
        s_gpu.tex_flip_x = p->tex_flip_x != 0;
        s_gpu.tex_flip_y = p->tex_flip_y != 0;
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
        s_gpu.cur_twin = static_cast<std::uint32_t>(mx) |
                         (static_cast<std::uint32_t>(my) << kByteShift) |
                         (static_cast<std::uint32_t>(ox) << kHalfWordShift) |
                         (static_cast<std::uint32_t>(oy) << kTopByteShift);
    }

    void Draw_SetAreaStart(int x, int y)
    {
        s_gpu.area_start_x = x;
        s_gpu.area_start_y = y;
    }

    void Draw_SetAreaEnd(int x, int y)
    {
        s_gpu.area_end_x = x;
        s_gpu.area_end_y = y;
        UpdateScissor();
    }

    void Draw_SetOffset(int x, int y)
    {
        Draw_FlushBuffer();
        s_gpu.draw_offset_x = x % kVramWidth;
        s_gpu.draw_offset_y = y % kVramHeight;
    }

    int Draw_SetHorizontalGrid(unsigned int source_width, unsigned int target_width)
    {
        if (source_width == 0 || target_width == 0)
        {
            return -1;
        }
        if (s_gpu.grid_src_w != source_width || s_gpu.grid_dst_w != target_width)
        {
            Draw_FlushBuffer();
            s_gpu.grid_src_w = source_width;
            s_gpu.grid_dst_w = target_width;
        }
        return 0;
    }

    void Draw_SetMask(int set_mask, int check_mask)
    {
        const bool next_set = set_mask != 0;
        const bool next_check = check_mask != 0;
        if (next_set != s_gpu.set_mask || next_check != s_gpu.check_mask)
        {
            Draw_FlushBuffer();
            s_gpu.set_mask = next_set;
            s_gpu.check_mask = next_check;
        }
    }

    void Draw_ClearImage(RECT* rect, std::uint8_t r, std::uint8_t g, std::uint8_t b)
    {
        if (rect == nullptr || rect->w <= 0 || rect->h <= 0)
        {
            return;
        }
        if (s_gpu.window == nullptr && !InitPlatform())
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
        FillTargetRect(s_gpu.vram_1x, kVramWidth, kVramHeight, area, r5, g5, b5);
        if (s_gpu.rgb24_shadow_valid)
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
        if (s_gpu.internal_res > 1U && s_gpu.display_nx != nullptr && !s_gpu.display_rgb24)
        {
            FillTargetRect(s_gpu.display_nx, kVramWidth * s_gpu.internal_res,
                           kVramHeight * s_gpu.internal_res, ScaleRect(area, s_gpu.internal_res),
                           r5, g5, b5);
        }
    }

    void Draw_LoadImage(RECT* rect, const GpuPacketWord* p)
    {
        if (rect == nullptr || p == nullptr || rect->w <= 0 || rect->h <= 0 ||
            rect->w * rect->h > kVramWidth * kVramHeight)
        {
            return;
        }
        if (s_gpu.window == nullptr && !InitPlatform())
        {
            return;
        }
        Draw_FlushBuffer();
        const SDL_Rect area = ClampToVram({rect->x, rect->y, rect->w, rect->h});
        if (area.w <= 0 || area.h <= 0)
        {
            return;
        }
        const std::size_t pixels =
            static_cast<std::size_t>(rect->w) * static_cast<std::size_t>(rect->h);
        const auto bytes = static_cast<Uint32>(pixels * kRgbaBytesPerPixel);
        Uint32 base_offset = 0;
        auto* mapped = MapUploadTransfer(bytes, base_offset);
        if (mapped == nullptr)
        {
            return;
        }
        const auto* src_words = reinterpret_cast<const std::uint16_t*>(p);
        ConvertRgb5551ToRgba(src_words, mapped, pixels);
        SDL_UnmapGPUTransferBuffer(s_gpu.device, s_gpu.upload_transfer);

        const auto offset =
            base_offset +
            static_cast<Uint32>((((area.y - rect->y) * rect->w) + (area.x - rect->x)) *
                                kRgbaBytesPerPixel);
        if (!UploadTransferToTexture(s_gpu.vram_1x, offset, static_cast<Uint32>(rect->w), area))
        {
            return;
        }
        if (s_gpu.rgb24_shadow_valid)
        {
            UpdateRgb24ShadowLoad(*rect, area, src_words);
        }
        MarkVramDirty(area);
        if (s_gpu.internal_res > 1U && s_gpu.display_nx != nullptr && !s_gpu.display_rgb24)
        {
            BlitTexture(s_gpu.vram_1x, area, s_gpu.display_nx, ScaleRect(area, s_gpu.internal_res),
                        false);
        }
    }

    void Draw_StoreImage(RECT* rect, GpuPacketWord* p)
    {
        if (rect == nullptr || p == nullptr || rect->w <= 0 || rect->h <= 0 || rect->x < 0 ||
            rect->y < 0 || rect->x + rect->w > kVramWidth || rect->y + rect->h > kVramHeight ||
            s_gpu.device == nullptr || s_gpu.vram_1x == nullptr)
        {
            return;
        }
        const Uint32 bytes =
            static_cast<Uint32>(rect->w) * static_cast<Uint32>(rect->h) * kRgbaBytesPerPixel;
        if (s_gpu.readback_count == kMaxPendingStores || s_gpu.readback_used + bytes > kVramBytes)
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
        const SDL_GPUTextureRegion region{s_gpu.vram_1x,
                                          0,
                                          0,
                                          static_cast<Uint32>(rect->x),
                                          static_cast<Uint32>(rect->y),
                                          0,
                                          static_cast<Uint32>(rect->w),
                                          static_cast<Uint32>(rect->h),
                                          1};
        const SDL_GPUTextureTransferInfo transfer{s_gpu.download_transfer, s_gpu.readback_used,
                                                  static_cast<Uint32>(rect->w),
                                                  static_cast<Uint32>(rect->h)};
        SDL_DownloadFromGPUTexture(copy, &region, &transfer);
        SDL_EndGPUCopyPass(copy);
        if (s_gpu.readback_fence != nullptr)
        {
            SDL_ReleaseGPUFence(s_gpu.device, s_gpu.readback_fence);
        }
        s_gpu.readback_fence = SDL_SubmitGPUCommandBufferAndAcquireFence(s_gpu.cmd);
        s_gpu.cmd = nullptr;
        s_gpu.upload_used = 0;
        s_gpu.upload_needs_cycle = true;
        s_gpu.readbacks[s_gpu.readback_count++] = {s_gpu.readback_used, rect->w, rect->h, p};
        s_gpu.readback_used =
            (s_gpu.readback_used + bytes + kReadbackAlign - 1U) & ~(kReadbackAlign - 1U);
    }

    int Draw_ExequeSync(void)
    {
        if (s_gpu.readback_count == 0)
        {
            return 0;
        }
        if (s_gpu.readback_fence != nullptr)
        {
            SDL_WaitForGPUFences(s_gpu.device, true, &s_gpu.readback_fence, 1);
            SDL_ReleaseGPUFence(s_gpu.device, s_gpu.readback_fence);
            s_gpu.readback_fence = nullptr;
        }
        const auto* mapped = static_cast<const std::uint8_t*>(
            SDL_MapGPUTransferBuffer(s_gpu.device, s_gpu.download_transfer, false));
        if (mapped != nullptr)
        {
            for (std::size_t i = 0; i < s_gpu.readback_count; ++i)
            {
                const ReadbackEntry& entry = s_gpu.readbacks[i];
                ConvertRgbaToRgb5551(
                    mapped + entry.offset, reinterpret_cast<std::uint16_t*>(entry.dst),
                    static_cast<std::size_t>(entry.w) * static_cast<std::size_t>(entry.h));
            }
            SDL_UnmapGPUTransferBuffer(s_gpu.device, s_gpu.download_transfer);
        }
        s_gpu.readback_count = 0;
        s_gpu.readback_used = 0;
        return 0;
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
        CopyTextureBounced(copy, s_gpu.vram_1x, s_gpu.vram_sample, {sx, sy, cw, ch}, dx, dy);
        if (s_gpu.internal_res > 1U && s_gpu.display_nx != nullptr && s_gpu.dst_nx != nullptr)
        {
            const int n = static_cast<int>(s_gpu.internal_res);
            CopyTextureBounced(copy, s_gpu.display_nx, s_gpu.dst_nx,
                               {sx * n, sy * n, cw * n, ch * n}, dx * n, dy * n);
        }
        SDL_EndGPUCopyPass(copy);
        s_gpu.rgb24_shadow_valid = false;
        MarkVramDirty({dx, dy, cw, ch});
    }

    void Draw_ResetBuffer(void)
    {
        s_gpu.vertex_count = 0;
        s_gpu.index_count = 0;
        s_gpu.batch_has_texture = false;
        s_gpu.batch_has_semitrans = false;
        s_gpu.pending_box = {0, 0, 0, 0};
    }

    int Draw_PushPrim(GpuPacketWord* packets, int max_len)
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

    void Draw_FlushBuffer(void)
    {
        if (s_gpu.vertex_count == 0 || s_gpu.index_count == 0)
        {
            return;
        }
        if (s_gpu.window == nullptr && !InitPlatform())
        {
            Draw_ResetBuffer();
            return;
        }
        SDL_GPUCommandBuffer* cmd = AcquireCmd();
        const bool needs_dst = s_gpu.batch_has_semitrans || s_gpu.check_mask;
        if (cmd == nullptr || !UploadBatchGeometry(cmd, needs_dst))
        {
            return;
        }

        DrawBatchToTarget(cmd, s_gpu.vram_1x, s_gpu.vram_sample, 1U);
        if (s_gpu.internal_res > 1U && s_gpu.display_nx != nullptr && s_gpu.dst_nx != nullptr)
        {
            DrawBatchToTarget(cmd, s_gpu.display_nx, needs_dst ? s_gpu.dst_nx : s_gpu.vram_sample,
                              s_gpu.internal_res);
        }
        ++s_gpu.frame_batches;
        s_gpu.frame_triangles += static_cast<std::uint32_t>(s_gpu.index_count / kTriIndices);
        s_gpu.rgb24_shadow_valid = false;
        MarkVramDirty(s_gpu.scissor);
        Draw_ResetBuffer();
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

namespace psx
{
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
constexpr int kAspectFillMode = 2;
constexpr int kDitherOffMode = 1;
constexpr int kDitherOnMode = 2;
constexpr int kVsyncOffMode = 1;
constexpr int kVsyncOnMode = 2;
constexpr int kVsyncLimitlessMode = 3;
constexpr Uint64 kPausedFallbackNs = 16666667ULL;

GpuSnapshotPod PackGpuSnapshotPod()
{
    GpuSnapshotPod pod{};
    pod.disp_x = s_gpu.disp_x;
    pod.disp_y = s_gpu.disp_y;
    pod.disp_w = s_gpu.disp_w;
    pod.disp_h = s_gpu.disp_h;
    pod.disp_horiz = s_gpu.disp_horiz;
    pod.draw_offset_x = s_gpu.draw_offset_x;
    pod.draw_offset_y = s_gpu.draw_offset_y;
    pod.area_start_x = s_gpu.area_start_x;
    pod.area_start_y = s_gpu.area_start_y;
    pod.area_end_x = s_gpu.area_end_x;
    pod.area_end_y = s_gpu.area_end_y;
    pod.cur_twin = s_gpu.cur_twin;
    pod.cur_tpage = s_gpu.cur_tpage;
    pod.flags = static_cast<std::uint8_t>(
        (s_gpu.disp_on ? kGpuFlagDispOn : 0U) | (s_gpu.display_rgb24 ? kGpuFlagRgb24 : 0U) |
        (s_gpu.tex_flip_x ? kGpuFlagFlipX : 0U) | (s_gpu.tex_flip_y ? kGpuFlagFlipY : 0U) |
        (s_gpu.dither_flag ? kGpuFlagDither : 0U) | (s_gpu.set_mask ? kGpuFlagSetMask : 0U) |
        (s_gpu.check_mask ? kGpuFlagCheckMask : 0U));
    return pod;
}

void ApplyGpuSnapshotPod(const GpuSnapshotPod& pod)
{
    s_gpu.disp_x = pod.disp_x;
    s_gpu.disp_y = pod.disp_y;
    s_gpu.disp_w = pod.disp_w;
    s_gpu.disp_h = pod.disp_h;
    s_gpu.disp_horiz = pod.disp_horiz;
    s_gpu.draw_offset_x = pod.draw_offset_x;
    s_gpu.draw_offset_y = pod.draw_offset_y;
    s_gpu.area_start_x = pod.area_start_x;
    s_gpu.area_start_y = pod.area_start_y;
    s_gpu.area_end_x = pod.area_end_x;
    s_gpu.area_end_y = pod.area_end_y;
    s_gpu.cur_twin = pod.cur_twin;
    s_gpu.cur_tpage = pod.cur_tpage;
    s_gpu.disp_on = (pod.flags & kGpuFlagDispOn) != 0U;
    s_gpu.display_rgb24 = (pod.flags & kGpuFlagRgb24) != 0U;
    s_gpu.tex_flip_x = (pod.flags & kGpuFlagFlipX) != 0U;
    s_gpu.tex_flip_y = (pod.flags & kGpuFlagFlipY) != 0U;
    s_gpu.dither_flag = (pod.flags & kGpuFlagDither) != 0U;
    s_gpu.set_mask = (pod.flags & kGpuFlagSetMask) != 0U;
    s_gpu.check_mask = (pod.flags & kGpuFlagCheckMask) != 0U;
    s_gpu.rgb24_dirty = true;
    const int sw = std::max(1, s_gpu.area_end_x - s_gpu.area_start_x + 1);
    const int sh = std::max(1, s_gpu.area_end_y - s_gpu.area_start_y + 1);
    s_gpu.scissor = ClampToVram({s_gpu.area_start_x, s_gpu.area_start_y, sw, sh});
}
}

OverlayGpuPrepareFn SetOverlayGpuPrepareCallback(OverlayGpuPrepareFn callback)
{
    const OverlayGpuPrepareFn prev = s_gpu.overlay_prepare_cb;
    s_gpu.overlay_prepare_cb = callback;
    return prev;
}

void SetFullscreen(bool fullscreen)
{
    if (fullscreen == s_gpu.pending_fullscreen && !s_gpu.fullscreen_dirty)
    {
        return;
    }
    s_gpu.pending_fullscreen = fullscreen;
    s_gpu.fullscreen_dirty = true;
}

bool IsFullscreen()
{
    return s_gpu.fullscreen_dirty ? s_gpu.pending_fullscreen : s_gpu.fullscreen;
}

void SetAspectMode(int mode)
{
    s_gpu.aspect_fill = (mode == kAspectFillMode);
    s_gpu.aspect_mode = (mode == 1) ? PSYZ_ASPECT_SQUARE : PSYZ_ASPECT_DISPLAY;
}

void SetPresentLinearFilter(bool linear)
{
    s_gpu.present_linear = linear;
}

void SetDitherMode(int mode)
{
    const bool next_force = (mode == kDitherOnMode);
    const PsyzDitherMode next_mode = (mode == kDitherOffMode) ? PSYZ_DITHER_OFF : PSYZ_DITHER_AUTO;
    if (next_force == s_gpu.dither_force_on && next_mode == s_gpu.dither_mode)
    {
        return;
    }
    Draw_FlushBuffer();
    s_gpu.dither_force_on = next_force;
    s_gpu.dither_mode = next_mode;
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
    s_gpu.debug_show_vram = show;
}

VideoStats GetVideoStats()
{
    VideoStats out{};
    out.frame_time_ms = s_gpu.stats.last_frame_time_us / kMicrosPerMs;
    out.draw_time_ms = s_gpu.stats.last_draw_time_us / kMicrosPerMs;
    out.fps = out.frame_time_ms > 0.0 ? (kMsPerSecond / out.frame_time_ms) : 0.0;
    out.internal_res = s_gpu.internal_res;
    out.gpu_batches = s_gpu.last_batches;
    out.gpu_triangles = s_gpu.last_triangles;
    out.gpu_hazard_flushes = s_gpu.last_hazard_flushes;
    out.driver_vsync = s_gpu.stats.using_driver_vsync;
    return out;
}

void PresentDisplay()
{
    if (SDL_GetAtomicInt(&s_gpu.timing_reset) != 0)
    {
        SDL_SetAtomicInt(&s_gpu.timing_reset, 0);
        s_gpu.last_frame_time = SDL_GetPerformanceCounter();
        s_gpu.frame_deadline = s_gpu.last_frame_time;
        s_gpu.finish_time = s_gpu.last_frame_time;
        if (s_gpu.init_ok)
        {
            ConfigureVSync(s_gpu.target_fps);
        }
    }
    PresentFrame();
    PollEvents();
    if (s_gpu.perf_freq == 0)
    {
        return;
    }
    const std::uint64_t end = SDL_GetPerformanceCounter();
    const auto to_us = [](std::uint64_t a, std::uint64_t b)
    {
        return static_cast<double>(b - a) * kMicrosPerSecond / static_cast<double>(s_gpu.perf_freq);
    };
    s_gpu.stats.last_frame_time_us = to_us(s_gpu.last_frame_time, end);
    s_gpu.stats.last_draw_time_us = to_us(s_gpu.last_frame_time, s_gpu.finish_time);
    s_gpu.stats.target_frame_time_us = s_gpu.target_frame_us;
    ++s_gpu.stats.total_frames;
    s_gpu.stats.using_driver_vsync = s_gpu.use_driver_vsync;
    s_gpu.last_frame_time = end;
}

void PresentPausedFrame()
{
    PresentFrame();
    PollEvents();
    if (s_gpu.vsync_mode == PSYZ_VSYNC_LIMITLESS)
    {
        SDL_DelayPrecise(kPausedFallbackNs);
        return;
    }
    PaceOneVBlank();
}

bool QuitRequested()
{
    return SDL_GetAtomicInt(&s_gpu.quit_requested) != 0;
}

void RequestQuit()
{
    SDL_SetAtomicInt(&s_gpu.quit_requested, 1);
}

void ShutdownPlatform()
{
    QuitPlatform();
}

void ResetGpuForSoftReset()
{
    Draw_Reset();
    s_gpu.disp_on = false;
    s_gpu.display_rgb24 = false;
    s_gpu.rgb24_dirty = true;
    s_gpu.rgb24_shadow_valid = false;
    s_gpu.draw_offset_x = 0;
    s_gpu.draw_offset_y = 0;
    s_gpu.area_start_x = 0;
    s_gpu.area_start_y = 0;
    s_gpu.area_end_x = kVramWidth - 1;
    s_gpu.area_end_y = kVramHeight - 1;
    s_gpu.scissor = {0, 0, kVramWidth, kVramHeight};
    if (s_gpu.init_ok && s_gpu.vram_1x != nullptr)
    {
        const SDL_Rect full{0, 0, kVramWidth, kVramHeight};
        FillTargetRect(s_gpu.vram_1x, kVramWidth, kVramHeight, full, 0, 0, 0);
        MarkVramDirty(full);
        if (s_gpu.internal_res > 1U && s_gpu.display_nx != nullptr)
        {
            FillTargetRect(s_gpu.display_nx, kVramWidth * s_gpu.internal_res,
                           kVramHeight * s_gpu.internal_res, ScaleRect(full, s_gpu.internal_res), 0,
                           0, 0);
        }
    }
}

bool CaptureVramAndGpuSnapshot(std::vector<std::uint8_t>& vram_out,
                               std::vector<std::uint8_t>& gpu_out)
{
    if (!s_gpu.init_ok || s_gpu.vram_1x == nullptr)
    {
        return false;
    }
    Draw_FlushBuffer();
    s_gpu.vram_rgba_scratch.resize(kVramBytes);
    if (!DownloadTextureRegion(s_gpu.vram_1x, 0, 0, kVramWidth, kVramHeight,
                               s_gpu.vram_rgba_scratch.data()))
    {
        return false;
    }
    vram_out.resize(kVramRgb5551Bytes);
    ConvertRgbaToRgb5551(s_gpu.vram_rgba_scratch.data(),
                         reinterpret_cast<std::uint16_t*>(vram_out.data()), kVramPixels);
    const GpuSnapshotPod pod = PackGpuSnapshotPod();
    gpu_out.resize(sizeof(pod));
    std::memcpy(gpu_out.data(), &pod, sizeof(pod));
    return true;
}

bool RestoreVramAndGpuSnapshot(std::span<const std::uint8_t> vram_in,
                               std::span<const std::uint8_t> gpu_in)
{
    if (!s_gpu.init_ok || s_gpu.vram_1x == nullptr || vram_in.size() != kVramRgb5551Bytes ||
        gpu_in.size() != sizeof(GpuSnapshotPod))
    {
        return false;
    }
    Draw_FlushBuffer();
    s_gpu.rgb24_shadow_valid = false;
    Uint32 offset = 0;
    auto* mapped = MapUploadTransfer(kVramBytes, offset);
    if (mapped == nullptr)
    {
        return false;
    }
    ConvertRgb5551ToRgba(reinterpret_cast<const std::uint16_t*>(vram_in.data()), mapped,
                         kVramPixels);
    SDL_UnmapGPUTransferBuffer(s_gpu.device, s_gpu.upload_transfer);

    const SDL_Rect full{0, 0, kVramWidth, kVramHeight};
    if (!UploadTransferToTexture(s_gpu.vram_1x, offset, static_cast<Uint32>(kVramWidth), full))
    {
        return false;
    }
    MarkVramDirty(full);
    if (s_gpu.internal_res > 1U && s_gpu.display_nx != nullptr)
    {
        BlitTexture(s_gpu.vram_1x, full, s_gpu.display_nx, ScaleRect(full, s_gpu.internal_res),
                    false);
    }
    GpuSnapshotPod pod{};
    std::memcpy(&pod, gpu_in.data(), sizeof(pod));
    ApplyGpuSnapshotPod(pod);
    return true;
}

}
