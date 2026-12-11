#pragma once

#include "psx/backend.h"
#include "psx/psyq/libgpu.h"
#include "psx/video.h"

#include "core/math.h"
#include "core/raii.h"
#include "frontend/video_sdl3.h"
#include <SDL3/SDL.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <unordered_map>
#include <vector>

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    using GpuPacketWord = std::uint32_t;

    void Draw_Reset(void);
    void Draw_DisplayEnable(unsigned int on);
    void Draw_DisplayArea(unsigned int x, unsigned int y);
    void Draw_DisplayHorizontalRange(unsigned int start, unsigned int end);
    void Draw_DisplayVerticalRange(unsigned int start, unsigned int end);
    void Draw_SetDisplayMode(const psx::VideoDisplayMode* mode);
    void Draw_SetTexpageMode(const psx::VideoTexpageMode* p);
    void Draw_SetTextureWindow(unsigned int mask_x, unsigned int mask_y, unsigned int off_x,
                               unsigned int off_y);
    void Draw_SetAreaStart(int x, int y);
    void Draw_SetAreaEnd(int x, int y);
    void Draw_SetOffset(int x, int y);
    int Draw_SetHorizontalGrid(unsigned int source_width, unsigned int target_width);
    void Draw_SetMask(int set_mask, int check_mask);
    void Draw_ClearImage(RECT* rect, std::uint8_t r, std::uint8_t g, std::uint8_t b);
    void Draw_LoadImage(RECT* rect, const GpuPacketWord* p);
    void Draw_StoreImage(RECT* rect, GpuPacketWord* p);
    void Draw_MoveImage(RECT* rect, unsigned int x, unsigned int y);
    int Draw_PushPrim(const GpuPacketWord* packets, int max_len);
    void Draw_FlushBuffer(void);
    void Draw_ResetBuffer(void);
    int Draw_ExequeSync(void);
    bool InitPlatform(void);
}

// NOLINTEND(readability-identifier-naming)

namespace frontend
{
namespace gpu_detail
{

struct GpuDeviceDeleter
{
    void operator()(SDL_GPUDevice* dev) const noexcept
    {
        if (dev != nullptr)
        {
            SDL_DestroyGPUDevice(dev);
        }
    }
};

using GpuDeviceHandle = core::UniqueHandle<SDL_GPUDevice, GpuDeviceDeleter>;
using GpuTextureHandle = core::BoundHandle<SDL_GPUDevice, SDL_GPUTexture, SDL_ReleaseGPUTexture>;
using GpuBufferHandle = core::BoundHandle<SDL_GPUDevice, SDL_GPUBuffer, SDL_ReleaseGPUBuffer>;
using GpuTransferBufferHandle =
    core::BoundHandle<SDL_GPUDevice, SDL_GPUTransferBuffer, SDL_ReleaseGPUTransferBuffer>;
using GpuPipelineHandle =
    core::BoundHandle<SDL_GPUDevice, SDL_GPUGraphicsPipeline, SDL_ReleaseGPUGraphicsPipeline>;
using GpuShaderHandle = core::BoundHandle<SDL_GPUDevice, SDL_GPUShader, SDL_ReleaseGPUShader>;
using GpuSamplerHandle = core::BoundHandle<SDL_GPUDevice, SDL_GPUSampler, SDL_ReleaseGPUSampler>;
using GpuFenceHandle = core::BoundHandle<SDL_GPUDevice, SDL_GPUFence, SDL_ReleaseGPUFence>;
using GpuWindowClaimHandle =
    core::BoundHandle<SDL_GPUDevice, SDL_Window, SDL_ReleaseWindowFromGPUDevice>;

inline constexpr int kVramWidth = 1024;
inline constexpr int kVramHeight = 512;
inline constexpr std::uint32_t kVramBytes =
    static_cast<std::uint32_t>(kVramWidth) * kVramHeight * 4U;
inline constexpr int kDefaultWindowWidth = 1280;
inline constexpr int kDefaultWindowHeight = 960;
inline constexpr unsigned kMaxInternalRes = 8U;
inline constexpr unsigned kAutoInternalResMax = 4U;
inline constexpr unsigned kMaxTextureDim = 16384U;
inline constexpr std::uint32_t kUploadAlign = 16U;
inline constexpr std::size_t kMaxVertices = 4096;
inline constexpr std::size_t kMaxIndices = (kMaxVertices / 4) * 6;
inline constexpr std::size_t kMaxPendingStores = 16;
inline constexpr std::uint32_t kReadbackAlign = 512U;
inline constexpr std::size_t kMaxFramesInFlight = 2;
inline constexpr double kNtscFps = 59.826;
inline constexpr double kPalFps = 50.0;
inline constexpr double kMicrosPerSecond = 1000000.0;
inline constexpr float kAspectFourThirds = 4.0F / 3.0F;
inline constexpr float kBaseHorizRange = 256.0F;
inline constexpr float kNtscActiveHorizRange = 280.0F;
inline constexpr float kPalActiveHorizRange = 276.66F;
inline constexpr float kNtscVisibleLines = 240.0F;
inline constexpr float kPalVisibleLines = 288.0F;
inline constexpr int kHorizRangeDivisor = 10;
inline constexpr double kRefreshTolerance = 0.05;
inline constexpr double kDefaultMonitorHz = 60.0;

inline constexpr std::uint16_t kTpageMask = 0x01FFU;
inline constexpr std::uint16_t kTpageDitherFlag = 0x0200U;
inline constexpr std::uint16_t kTpageCanDitherBit = 0x1000U;
inline constexpr std::uint16_t kTpagePolygonBit = 0x2000U;
inline constexpr std::uint16_t kTpageDitherBit = 0x4000U;
inline constexpr std::uint16_t kTpageNoTextureBit = 0x8000U;
inline constexpr std::uint8_t kPrimSemiTrans = 0x02U;
inline constexpr std::uint8_t kPrimTextured = 0x04U;
inline constexpr std::uint8_t kPrimExtraVertex = 0x08U;
inline constexpr std::uint8_t kPrimGouraud = 0x10U;
inline constexpr std::uint8_t kPrimTriangle = 0x20U;
inline constexpr std::uint8_t kPrimTypeMask = 0x60U;
inline constexpr std::uint8_t kPrimLineFlag = 0x40U;
inline constexpr std::uint8_t kPrimTileFlag = 0x60U;
inline constexpr std::uint8_t kNeutralTint = 0x80U;
inline constexpr std::uint8_t kSemiAlpha = 0x80U;
inline constexpr std::uint8_t kOpaqueAlpha = 0xFFU;
inline constexpr std::uint32_t kDefaultTwin = 0x0000FFFFU;
inline constexpr unsigned kCoordBits = 11U;
inline constexpr int kChannel5Max = 31;
inline constexpr int kChannel8Max = 255;
inline constexpr int kChannel5Round = 15;
inline constexpr int kChannel8Round = 127;
inline constexpr unsigned kColor8To5Shift = 3U;
inline constexpr std::size_t kAlphaChannel = 3U;
inline constexpr std::size_t kTriVertices = 3U;
inline constexpr std::size_t kQuadVertices = 4U;
inline constexpr std::size_t kTriIndices = 3U;
inline constexpr std::size_t kQuadIndices = 6U;
inline constexpr Uint32 kClearQuadVertices = 4U;
inline constexpr Uint32 kPresentTriangleVertices = 3U;
inline constexpr std::uint32_t kHalfWordMask = 0xFFFFU;
inline constexpr unsigned kHalfWordShift = 16U;
inline constexpr std::uint32_t kByteMask = 0xFFU;
inline constexpr unsigned kByteShift = 8U;
inline constexpr unsigned kTopByteShift = 24U;
inline constexpr unsigned kTwoBitMask = 3U;
inline constexpr std::uint32_t kTileWidthMask = 0x3FFU;
inline constexpr std::uint32_t kTileHeightMask = 0x1FFU;
inline constexpr std::size_t kVramPixels = static_cast<std::size_t>(kVramWidth) * kVramHeight;
inline constexpr std::size_t kVramRgb5551Bytes = kVramPixels * sizeof(std::uint16_t);
inline constexpr double kMsPerSecond = 1000.0;
inline constexpr double kMicrosPerMs = 1000.0;
inline constexpr std::uint16_t kStpMask = 0x8000U;
inline constexpr std::uint8_t kAlphaThreshold = 0x80U;
inline constexpr std::size_t kTitleCapacity = 256;
inline constexpr int kRgb24BytesPerPixel = 3;
inline constexpr int kRgbaBytesPerPixel = 4;
inline constexpr std::uint32_t kDefaultDisplayWidth = 256;
inline constexpr std::uint32_t kDefaultDisplayHeight = 240;
inline constexpr std::uint32_t kWidth320 = 320;
inline constexpr std::uint32_t kWidth384 = 384;
inline constexpr std::uint32_t kWidth512 = 512;
inline constexpr std::uint32_t kWidth640 = 640;
inline constexpr std::uint32_t kHeight480 = 480;
inline constexpr int kWideBaseWidth = 320;
inline constexpr int kWideBaseHeight = 480;
inline constexpr int kOutputFilterMax = static_cast<int>(OutputFilter::Fsr1);
inline constexpr int kTextureFilterMax = static_cast<int>(TextureFilter::PixelArtAA);
inline constexpr int kPostFilterMax = static_cast<int>(PostFilter::SmaaCrtHeavy);
inline constexpr int kPostAaModeMax = static_cast<int>(PostAaMode::Smaa);
inline constexpr int kDisplayEffectMax = static_cast<int>(DisplayEffect::NtscCrtHeavy);
inline constexpr int kTexturePolicyMax = static_cast<int>(TexturePolicy::SpritesOnly);
inline constexpr int kTextureScaleAlgoMax = static_cast<int>(TextureScaleAlgo::Hqx);
inline constexpr int kAntiAliasModeMax = static_cast<int>(AntiAliasMode::Ssaa2x);
inline constexpr int kDitherModeMax = static_cast<int>(DitherMode::Deband);
inline constexpr std::size_t kVramUploadCacheSlots = 256U;
inline constexpr std::uint64_t kDefaultTexScaleCacheBudgetBytes = 64ULL * 1024ULL * 1024ULL;
inline constexpr std::size_t kShadowTileRows = 32U;

struct TexScaleKey
{
    std::uint64_t tex_hash = 0U;
    std::uint64_t clut_hash = 0U;
    std::uint32_t twin = kDefaultTwin;
    std::uint16_t tex_w = 0U;
    std::uint16_t tex_h = 0U;
    std::uint8_t bpp = 0U;
    std::uint8_t scale = 0U;
    std::uint8_t algo = 0U;

    [[nodiscard]] bool operator==(const TexScaleKey&) const noexcept = default;
};

struct TexScaleKeyHash
{
    [[nodiscard]] std::size_t operator()(const TexScaleKey& k) const noexcept;
};

struct TexScaleEntry
{
    GpuTextureHandle texture;
    std::uint64_t bytes = 0U;
    std::uint64_t last_used = 0U;
};

struct BatchTexRun
{
    std::uint32_t first_index = 0U;
    std::uint32_t index_count = 0U;
    SDL_GPUTexture* tex = nullptr;
    SDL_Rect texel_rect{0, 0, 0, 0};
    int scale = 0;
};

enum class PostSlot : std::size_t
{
    Downsample = 0U,
    Chroma = 1U,
    Deband = 2U,
    Fxaa = 3U,
    SmaaEdge = 4U,
    SmaaWeight = 5U,
    SmaaBlend = 6U,
    FsrEasu = 7U,
    FsrRcas = 8U,
    DisplayPre = 9U,
    DisplayMid = 10U,
    DisplayPost = 11U,
    Count = 12U,
};

inline constexpr std::size_t kPostSlotCount = static_cast<std::size_t>(PostSlot::Count);

struct PostPassResource
{
    GpuPipelineHandle pipe;
    SDL_GPUTextureFormat pipe_format = SDL_GPU_TEXTUREFORMAT_INVALID;
    const std::uint8_t* pipe_spv = nullptr;
    GpuTextureHandle target;
    unsigned target_w = 0;
    unsigned target_h = 0;

    void Reset() noexcept
    {
        pipe.Reset();
        pipe_format = SDL_GPU_TEXTUREFORMAT_INVALID;
        pipe_spv = nullptr;
        target.Reset();
        target_w = 0;
        target_h = 0;
    }
};

struct VramUploadEntry
{
    SDL_Rect rect{0, 0, 0, 0};
    std::uint64_t hash = 0U;
    std::uint64_t last_used = 0U;
    bool valid = false;
};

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
    float poly_shift_x = 0.0F;
    float poly_shift_y = 0.0F;
};

struct FragUbo
{
    std::uint32_t set_mask = 0;
    std::uint32_t check_mask = 0;
    std::uint32_t flags = 0;
    std::uint32_t dither_scale = 1;
    std::int32_t tex_origin_u = 0;
    std::int32_t tex_origin_v = 0;
    std::int32_t tex_width = 0;
    std::int32_t tex_height = 0;
};

struct ClearUbo
{
    float target_width = 0.0F;
    float target_height = 0.0F;
    float pad0 = 0.0F;
    float pad1 = 0.0F;
};

struct PresentUbo
{
    float src_x = 0.0F;
    float src_y = 0.0F;
    float src_w = 0.0F;
    float src_h = 0.0F;
    float tex_w = 0.0F;
    float tex_h = 0.0F;
    float dst_w = 0.0F;
    float dst_h = 0.0F;
    float preset = 0.0F;
    float disp_h = 0.0F;
    float disp_w = 0.0F;
    float pad = 0.0F;
};

struct ReadbackEntry
{
    std::uint32_t offset = 0;
    int w = 0;
    int h = 0;
    GpuPacketWord* dst = nullptr;
};

}

struct TexWindowParams;

namespace gpu_detail
{
struct PassSource
{
    SDL_GPUTexture* tex = nullptr;
    SDL_Rect rect{0, 0, 0, 0};
    unsigned tex_w = 0;
    unsigned tex_h = 0;
};

using DecodePsxFn = void (*)(std::span<const std::uint16_t> vram_shadow, int page_x, int page_y,
                             int bpp, std::uint16_t clut, int reg_x, int reg_y, int reg_w,
                             int reg_h, std::span<std::uint32_t> dst);
using UpscaleRgbaFn = void (*)(std::span<const std::uint32_t> src, int w, int h, int scale,
                               const TexWindowParams& twin, std::span<std::uint32_t> dst,
                               TextureScaleAlgo algo, std::span<std::uint32_t> scratch);
using PostFilterFn = bool (*)(SDL_GPUCommandBuffer* cmd, PassSource& cur,
                              SDL_GPUTexture* target_tex, SDL_GPUTextureFormat target_fmt,
                              const SDL_Rect& dst_rect, PostAaMode post_aa,
                              DisplayEffect disp_effect, int output_filter);
}

struct GpuContext
{
    SDL_Window* window = nullptr;
    gpu_detail::GpuDeviceHandle device;
    gpu_detail::GpuWindowClaimHandle window_claim;
    bool swapchain_acquire_warned = false;
    bool headless_mode = false;
    bool initialized = false;
    bool init_ok = false;
    bool debug_show_vram = false;
    bool present_linear = false;
    int present_shader = static_cast<int>(OutputFilter::Nearest);
    PostFilter post_filter = PostFilter::None;
    PostAaMode post_aa_mode = PostAaMode::None;
    DisplayEffect display_effect = DisplayEffect::None;
    TexturePolicy texture_policy = TexturePolicy::All;
    AspectMode present_aspect_mode = AspectMode::FourThree;
    bool widescreen_auto = false;
    bool widescreen_pending = false;
    int pending_widescreen_extra_cols = 0;
    int dither_setting = 0;
    bool dither_force_on = false;
    bool color_24bit = false;
    bool chroma_smooth = false;
    AntiAliasMode aa_mode = AntiAliasMode::Off;
    int tex_3d_filter = 0;
    int texture_scale = 0;
    int texture_scale_algo = 0;
    bool display_target_dirty = false;
    bool flash_reduction = false;
    float frame_flash_peak = 0.0F;
    float flash_damp_alpha = 0.0F;
    SDL_Rect last_dst_rect{0, 0, 0, 0};

    gpu_detail::GpuTextureHandle vram_1x;
    gpu_detail::GpuTextureHandle vram_sample;
    gpu_detail::GpuTextureHandle display_nx;
    gpu_detail::GpuTextureHandle dst_nx;
    unsigned display_nx_scale = 0;
    gpu_detail::GpuTextureHandle msaa_target;
    SDL_GPUSampleCount msaa_samples = SDL_GPU_SAMPLECOUNT_1;
    bool msaa_dirty = false;
    gpu_detail::GpuTextureHandle wide_target;
    gpu_detail::GpuTextureHandle wide_dst;
    gpu_detail::GpuTextureHandle wide_msaa_target;
    bool wide_msaa_dirty = false;
    unsigned wide_target_w = 0;
    unsigned wide_target_h = 0;
    unsigned wide_target_scale = 0;
    gpu_detail::GpuTextureHandle present_tex;
    unsigned present_tex_w = 0;
    unsigned present_tex_h = 0;
    gpu_detail::GpuTextureHandle rgb24_tex;
    unsigned rgb24_tex_w = 0;
    unsigned rgb24_tex_h = 0;
    gpu_detail::GpuTextureHandle composite_tex;
    unsigned composite_tex_w = 0;
    unsigned composite_tex_h = 0;
    SDL_GPUTextureFormat composite_tex_format = SDL_GPU_TEXTUREFORMAT_INVALID;
    bool rgb24_dirty = true;
    std::vector<std::uint16_t> rgb24_shadow;
    bool rgb24_shadow_valid = false;
    gpu_detail::GpuSamplerHandle sampler;
    gpu_detail::GpuSamplerHandle linear_sampler;
    gpu_detail::GpuBufferHandle vbuf;
    gpu_detail::GpuBufferHandle ibuf;
    gpu_detail::GpuBufferHandle clear_vbuf;
    gpu_detail::GpuTransferBufferHandle vtx_transfer;
    gpu_detail::GpuTransferBufferHandle upload_transfer;
    gpu_detail::GpuTransferBufferHandle download_transfer;
    std::uint32_t upload_used = 0;
    bool upload_needs_cycle = true;
    gpu_detail::GpuPipelineHandle psx_pipe;
    gpu_detail::GpuPipelineHandle psx_msaa_pipe;
    gpu_detail::GpuPipelineHandle msaa_seed_pipe;
    SDL_GPUSampleCount msaa_pipe_samples = SDL_GPU_SAMPLECOUNT_1;
    gpu_detail::GpuPipelineHandle clear_pipe;
    gpu_detail::GpuPipelineHandle present_pipe;
    SDL_GPUTextureFormat present_pipe_format = SDL_GPU_TEXTUREFORMAT_INVALID;
    std::array<gpu_detail::PostPassResource, gpu_detail::kPostSlotCount> post_passes{};
    SDL_GPUCommandBuffer* cmd = nullptr;
    std::array<gpu_detail::GpuFenceHandle, gpu_detail::kMaxFramesInFlight> frame_fences{};
    std::size_t frame_fence_idx = 0;

    std::array<gpu_detail::ReadbackEntry, gpu_detail::kMaxPendingStores> readbacks{};
    std::size_t readback_count = 0;
    std::uint32_t readback_used = 0;
    gpu_detail::GpuFenceHandle readback_fence;

    std::array<gpu_detail::GpuVertex, gpu_detail::kMaxVertices> vertices{};
    std::array<std::uint16_t, gpu_detail::kMaxIndices> indices{};
    std::size_t vertex_count = 0;
    std::size_t index_count = 0;
    bool batch_has_texture = false;
    bool batch_has_semitrans = false;
    SDL_Rect pending_box{0, 0, 0, 0};
    SDL_Rect wide_pending_box{0, 0, 0, 0};
    SDL_Rect vram_dirty{0, 0, 0, 0};

    std::uint16_t cur_tpage = 0;
    std::uint32_t cur_twin = gpu_detail::kDefaultTwin;
    bool tex_flip_x = false;
    bool tex_flip_y = false;
    bool dither_flag = false;
    bool set_mask = false;
    bool check_mask = false;
    unsigned grid_src_w = 1;
    unsigned grid_dst_w = 1;

    bool disp_on = false;
    bool display_rgb24 = false;
    bool display_pal = false;
    int disp_x = 0;
    int disp_y = 0;
    int disp_w = static_cast<int>(gpu_detail::kDefaultDisplayWidth);
    int disp_h = static_cast<int>(gpu_detail::kDefaultDisplayHeight);
    int cur_disp_w = -1;
    int cur_disp_h = -1;
    int disp_horiz = static_cast<int>(gpu_detail::kDefaultDisplayWidth);
    int disp_v_lines = static_cast<int>(gpu_detail::kDefaultDisplayHeight);
    int draw_offset_x = 0;
    int draw_offset_y = 0;
    int area_start_x = 0;
    int area_start_y = 0;
    int area_end_x = gpu_detail::kVramWidth - 1;
    int area_end_y = gpu_detail::kVramHeight - 1;
    SDL_Rect scissor{0, 0, gpu_detail::kVramWidth, gpu_detail::kVramHeight};

    unsigned internal_res = 1;
    unsigned pending_internal_res = 1;
    int win_w = gpu_detail::kDefaultWindowWidth;
    int win_h = gpu_detail::kDefaultWindowHeight;
    PsyzAspectMode aspect_mode = PSYZ_ASPECT_DISPLAY;
    PsyzVsyncMode vsync_mode = PSYZ_VSYNC_AUTO;
    PsyzVsyncMode pending_vsync_mode = PSYZ_VSYNC_AUTO;
    bool vsync_dirty = false;
    int applied_present_mode = -1;
    PsyzDitherMode dither_mode = PSYZ_DITHER_AUTO;
    PsyzSize res_request{0, 0};
    PsyzAnchor anchor = PSYZ_ANCHOR_CENTER;
    PsyzSize simulated_display{0, 0};
    bool use_driver_vsync = false;

    double target_fps = gpu_detail::kNtscFps;
    double target_frame_us = gpu_detail::kMicrosPerSecond / gpu_detail::kNtscFps;
    std::uint64_t perf_freq = 0;
    std::uint64_t last_frame_time = 0;
    std::uint64_t finish_time = 0;
    // Swapchain acquire blocks on vsync; kept out of the frame's draw time.
    std::uint64_t acquire_wait_ticks = 0;
    PsyzVideoStats stats{};
    std::uint32_t frame_batches = 0;
    std::uint32_t frame_triangles = 0;
    std::uint32_t frame_hazard_flushes = 0;
    std::uint32_t last_batches = 0;
    std::uint32_t last_triangles = 0;
    std::uint32_t last_hazard_flushes = 0;
    std::vector<std::uint8_t> vram_rgba_scratch;
    std::array<gpu_detail::VramUploadEntry, gpu_detail::kVramUploadCacheSlots> upload_cache{};
    std::uint64_t upload_cache_clock = 0U;
    std::uint64_t upload_total = 0U;
    std::uint64_t upload_skips = 0U;
    std::array<std::uint64_t, gpu_detail::kShadowTileRows> shadow_valid_tiles{};
    std::unordered_map<gpu_detail::TexScaleKey, gpu_detail::TexScaleEntry,
                       gpu_detail::TexScaleKeyHash>
        tex_scale_cache;
    std::uint64_t tex_scale_cache_bytes = 0U;
    std::uint64_t tex_scale_budget_bytes = gpu_detail::kDefaultTexScaleCacheBudgetBytes;
    std::uint64_t tex_scale_clock = 0U;
    std::uint64_t tex_scale_hits = 0U;
    std::uint64_t tex_scale_misses = 0U;
    std::uint64_t tex_scale_evictions = 0U;
    double tex_scale_upload_us = 0.0;
    gpu_detail::GpuTransferBufferHandle tex_scale_transfer;
    Uint32 tex_scale_transfer_bytes = 0U;
    Uint32 tex_scale_transfer_used = 0U;
    bool tex_scale_transfer_cycle = true;
    std::vector<std::uint32_t> tex_scale_src_scratch;
    std::vector<std::uint32_t> tex_scale_mid_scratch;
    std::vector<std::uint32_t> tex_scale_dst_scratch;
    std::vector<gpu_detail::BatchTexRun> batch_tex_runs;

    frontend::IOverlayHooks* overlay_hooks = nullptr;
    gpu_detail::DecodePsxFn decode_psx_fn = nullptr;
    gpu_detail::UpscaleRgbaFn upscale_fn = nullptr;
    gpu_detail::PostFilterFn post_filter_fn = nullptr;
};

namespace gpu_detail
{
GpuContext& ActiveGpu();

inline std::uint8_t Color5To8(unsigned c5)
{
    return static_cast<std::uint8_t>(core::DivRoundNearest(c5 * kChannel8Max, kChannel5Max));
}

inline unsigned Color8To5(unsigned c8)
{
    return core::DivRoundNearest(c8 * kChannel5Max, kChannel8Max);
}

inline std::uint8_t To15BitChannel(std::uint8_t c)
{
    return Color5To8(static_cast<unsigned>(c) >> kColor8To5Shift);
}

inline bool RectsIntersect(const SDL_Rect& a, const SDL_Rect& b)
{
    return a.w > 0 && a.h > 0 && b.w > 0 && b.h > 0 && a.x < b.x + b.w && b.x < a.x + a.w &&
           a.y < b.y + b.h && b.y < a.y + a.h;
}

inline SDL_Rect UnionRect(const SDL_Rect& a, const SDL_Rect& b)
{
    if (a.w <= 0 || a.h <= 0)
    {
        return b;
    }
    if (b.w <= 0 || b.h <= 0)
    {
        return a;
    }
    const int x0 = a.x < b.x ? a.x : b.x;
    const int y0 = a.y < b.y ? a.y : b.y;
    const int x1 = (a.x + a.w) > (b.x + b.w) ? (a.x + a.w) : (b.x + b.w);
    const int y1 = (a.y + a.h) > (b.y + b.h) ? (a.y + a.h) : (b.y + b.h);
    return {x0, y0, x1 - x0, y1 - y0};
}

inline SDL_Rect ClampToVram(const SDL_Rect& r)
{
    const int x0 = core::Clamp(r.x, 0, kVramWidth);
    const int y0 = core::Clamp(r.y, 0, kVramHeight);
    const int rx1 = r.x + r.w;
    const int ry1 = r.y + r.h;
    const int x1 = core::Clamp(rx1, x0, kVramWidth);
    const int y1 = core::Clamp(ry1, y0, kVramHeight);
    return {x0, y0, x1 - x0, y1 - y0};
}

inline SDL_Rect ScaleRect(const SDL_Rect& r, unsigned scale)
{
    const int n = static_cast<int>(scale);
    return {r.x * n, r.y * n, r.w * n, r.h * n};
}

SDL_GPUCommandBuffer* AcquireCmd();
void SubmitCmd();
void SubmitCmdAndWait();
void SubmitFrame();
SDL_GPUGraphicsPipeline* EnsurePresentPipeline(SDL_GPUTextureFormat format);
SDL_GPUGraphicsPipeline* EnsurePostPipeline(PostPassResource& slot, const std::uint8_t* spv,
                                            std::size_t spv_len, SDL_GPUTextureFormat format,
                                            std::uint32_t samplers = 1U);
SDL_GPUTexture* EnsurePostTarget(PostPassResource& slot, unsigned w, unsigned h);
PostPassResource& PostPass(PostSlot slot) noexcept;
void ReleaseUnusedPostPasses();
bool EnsureMsaaPipelines(SDL_GPUSampleCount samples);
void ReleaseMsaaPipelines();
[[nodiscard]] SDL_GPUSampleCount ResolveMsaaSampleCount() noexcept;
[[nodiscard]] bool HasDisplayTarget() noexcept;
[[nodiscard]] unsigned ActiveRenderScale() noexcept;
[[nodiscard]] bool NeedsDisplayTarget(unsigned logical_res) noexcept;
[[nodiscard]] unsigned TargetRenderScaleFor(unsigned logical_res) noexcept;
[[nodiscard]] unsigned SampleCountMultiplier(SDL_GPUSampleCount samples) noexcept;
SDL_GPUTexture* CreateMsaaTexture2D(SDL_GPUDevice* dev, unsigned w, unsigned h,
                                    SDL_GPUTextureFormat format, SDL_GPUSampleCount samples);
void ConfigureVSync(double target_fps);
void UpdateTargetFramerate(double fps);
void ApplyPendingDisplaySettings();
void ApplyDisplayPendingChanges();
void ApplyPendingWidescreen();
[[nodiscard]] PresentRect DrawableSafeArea(int width, int height) noexcept;
bool InitGpuDevice(SDL_Window* window, bool headless);
void ShutdownGpuDevice();
void ResetGpuState();
void GpuNotifyWindowResized(int width, int height);
void GpuNotifyDisplayChanged();
void GpuPrepareForSurfaceChange();
void SetHostInitError(std::string_view message);

void ConvertRgb5551ToRgba(const std::uint16_t* src, std::uint8_t* dst, std::size_t pixels);
void ConvertRgbaToRgb5551(const std::uint8_t* src, std::uint16_t* dst, std::size_t pixels);
bool Rgb24Overlaps(const SDL_Rect& r);
void MarkVramDirty(const SDL_Rect& rect);
void InvalidateUploadCache(const SDL_Rect& dirty) noexcept;
[[nodiscard]] bool LookupUploadCache(const SDL_Rect& area, std::uint64_t hash) noexcept;
void RecordUploadCache(const SDL_Rect& area, std::uint64_t hash) noexcept;
void ClearUploadCache();
void MarkShadowTilesValid(const SDL_Rect& rect) noexcept;
void MarkShadowTilesInvalid(const SDL_Rect& rect) noexcept;
[[nodiscard]] bool AreShadowTilesValid(const SDL_Rect& rect) noexcept;
void ReleaseTexScaleCache();
void ResetTexScaleTransferCursor() noexcept;
void PrepareBatchTexScaleRuns(SDL_GPUCommandBuffer* cmd);
[[nodiscard]] int NormalizeTextureScale(int scale) noexcept;
bool EnsureRgb24Shadow();
void ReleaseRgb24Shadow() noexcept;
bool CreateBuffersAndTextures();
bool EnsureDstNx();
void ReleaseDisplayTargets();
void ReleaseScaledTargets();
[[nodiscard]] int WideLogicalWidth() noexcept;
[[nodiscard]] bool IsMainDisplayScissor(const SDL_Rect& sc) noexcept;
[[nodiscard]] bool IsFullWidthMainDisplayScissor(const SDL_Rect& sc) noexcept;
[[nodiscard]] SDL_Rect WideScissorRect(const SDL_Rect& sc, int extra_cols) noexcept;
[[nodiscard]] SDL_Rect ClampToWide(const SDL_Rect& r) noexcept;
bool EnsureWideTarget();
bool EnsureWideDst();
void ReleaseWideTargets();
void SyncVramDisplayBuffersToWide();
[[nodiscard]] bool WidePresentActive() noexcept;
[[nodiscard]] int EffectiveDisplayWidth() noexcept;
void ApplyPendingInternalRes();
void FillTargetRect(SDL_GPUTexture* target, unsigned target_w, unsigned target_h,
                    const SDL_Rect& area, std::uint8_t r, std::uint8_t g, std::uint8_t b);
void BlitTexture(SDL_GPUTexture* src, const SDL_Rect& s, SDL_GPUTexture* dst, const SDL_Rect& d,
                 bool clear, bool linear = false);
void CopyTextureRegion(SDL_GPUCopyPass* copy, SDL_GPUTexture* src_tex, SDL_GPUTexture* dst_tex,
                       const SDL_Rect& area);
void CopyTextureBounced(SDL_GPUCopyPass* copy, SDL_GPUTexture* target, SDL_GPUTexture* staging,
                        const SDL_Rect& src, int dst_x, int dst_y);
std::uint8_t* MapUploadTransfer(Uint32 bytes, Uint32& out_offset);
bool UploadTransferToTexture(SDL_GPUTexture* dst_tex, Uint32 offset, Uint32 pixels_per_row,
                             const SDL_Rect& dst_rect);
void EnsurePresentTexture(unsigned w, unsigned h);
SDL_GPUTexture* CreateTexture2D(SDL_GPUDevice* dev, unsigned w, unsigned h,
                                SDL_GPUTextureFormat format, SDL_GPUTextureUsageFlags usage);
SDL_GPUTexture* PrepareRgb24();
void HandleRgb24ModeTransition(bool prev_rgb24);
bool DownloadTextureRegion(SDL_GPUTexture* tex, int x, int y, int w, int h, std::uint8_t* out);

void PresentFrame(bool flush_pending = true);
unsigned char* AllocRgb24Region(int x, int y, int w, int h);
void DrawFullscreenPassBindings(SDL_GPUCommandBuffer* cmd, SDL_GPUGraphicsPipeline* pipe,
                                SDL_GPUTexture* target_tex, bool clear_target,
                                const SDL_Rect& viewport_rect,
                                std::span<const SDL_GPUTextureSamplerBinding> bindings,
                                const PresentUbo& ubo);
void DrawFullscreenPass(SDL_GPUCommandBuffer* cmd, SDL_GPUGraphicsPipeline* pipe,
                        SDL_GPUTexture* target_tex, bool clear_target,
                        const SDL_Rect& viewport_rect, SDL_GPUTexture* src_tex,
                        const PresentUbo& ubo);
PresentUbo MakePresentUbo(const SDL_Rect& src_rect, unsigned src_tex_w, unsigned src_tex_h,
                          const SDL_Rect& dst_rect, float param0) noexcept;

}
}
