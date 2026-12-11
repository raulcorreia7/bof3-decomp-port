#pragma once

#include "psx/video.h"

#include <cstdint>
#include <span>
#include <vector>

struct SDL_GPUCommandBuffer;
struct SDL_GPUDevice;
struct SDL_GPURenderPass;
struct SDL_Window;

namespace frontend
{

inline constexpr int kVsyncAuto = 0;
inline constexpr int kVsyncOff = 1;
inline constexpr int kVsyncOn = 2;
inline constexpr int kVsyncLimitless = 3;

enum class AspectMode : int
{
    FourThree = 0,
    Integer = 1,
    Stretch = 2,
    Crop16x9 = 3,
    ConsolePar = 4,
};

enum class TextureFilter : int
{
    Nearest = 0,
    Bilinear = 1,
    SharpBilinear = 2,
    PixelArtAA = 3,
};

enum class TextureScale : int
{
    Off = 0,
    Scale2x = 2,
    Scale4x = 4,
};

enum class TextureScaleAlgo : int
{
    Xbrz = 0,
    Mmpx = 1,
    ScaleFx = 2,
    Hqx = 3,
};

enum class AntiAliasMode : int
{
    Off = 0,
    Msaa2x = 1,
    Msaa4x = 2,
    Ssaa2x = 3,
};

enum class DitherMode : int
{
    Auto = 0,
    Off = 1,
    On = 2,
    Deband = 3,
};

enum class OutputFilter : int
{
    SharpBilinear = 0,
    Nearest = 1,
    Bilinear = 2,
    Bicubic = 3,
    PixelArtAA = 4,
    Lanczos = 5,
    Cas = 6,
    Fsr1 = 7,
};

enum class PostAaMode : int
{
    None = 0,
    Fxaa = 1,
    Smaa = 2,
};

enum class DisplayEffect : int
{
    None = 0,
    Crt = 1,
    CrtHeavy = 2,
    Ntsc = 3,
    Lcd = 4,
    NtscCrt = 5,
    NtscCrtHeavy = 6,
};

enum class TexturePolicy : int
{
    All = 0,
    PolysOnly = 1,
    SpritesOnly = 2,
};

enum class PostFilter : int
{
    None = 0,
    Fxaa = 1,
    Crt = 2,
    FxaaCrt = 3,
    Smaa = 4,
    CrtHeavy = 5,
    Ntsc = 6,
    Lcd = 7,
    SmaaCrt = 8,
    SmaaCrtHeavy = 9,
};

struct PresentRect
{
    int x = 0;
    int y = 0;
    int w = 0;
    int h = 0;

    [[nodiscard]] constexpr bool operator==(const PresentRect&) const noexcept = default;
};

struct PresentLayout
{
    PresentRect src{};
    PresentRect dst{};

    [[nodiscard]] constexpr bool operator==(const PresentLayout&) const noexcept = default;
};

[[nodiscard]] PresentLayout ComputePresentLayout(AspectMode mode, int win_w, int win_h,
                                                 PresentRect full_src, int disp_w, int disp_h,
                                                 float display_aspect) noexcept;
[[nodiscard]] float ConsoleDisplayAspect(int disp_horiz, int disp_v_lines, bool is_pal) noexcept;
[[nodiscard]] PresentRect MapSafeAreaToDrawable(PresentRect safe, int window_w, int window_h,
                                                int drawable_w, int drawable_h) noexcept;

struct VideoConfigSnapshot
{
    std::uint32_t internal_res = 1;
    AspectMode aspect_mode = AspectMode::FourThree;
    int output_filter = 0;
    int post_filter = 0;
    int post_aa_mode = 0;
    int display_effect = 0;
    int tex_3d_filter = 0;
    int texture_policy = 0;
    int dither_mode = 0;
    bool color_24bit = false;
    bool chroma_smooth = false;
    int aa_mode = 0;
    int tex_scale_algo = 0;
    bool present_linear = false;
    bool flash_reduction = false;
    int vsync_mode = kVsyncAuto;
};

[[nodiscard]] VideoConfigSnapshot GetVideoConfigSnapshot() noexcept;

struct DisplayViewport
{
    int x = 0;
    int y = 0;
    int w = 0;
    int h = 0;
    int disp_w = 320;
    int disp_h = 240;
};

struct VideoStats
{
    double frame_time_ms = 0.0;
    double draw_time_ms = 0.0;
    double fps = 0.0;
    std::uint32_t internal_res = 1;
    std::uint32_t gpu_batches = 0;
    std::uint32_t gpu_triangles = 0;
    std::uint32_t gpu_hazard_flushes = 0;
    std::uint64_t vram_used_bytes = 0;
    std::uint64_t vram_upload_total = 0;
    std::uint64_t vram_upload_skips = 0;
    std::uint64_t tex_scale_cache_hits = 0;
    std::uint64_t tex_scale_cache_misses = 0;
    std::uint64_t tex_scale_evictions = 0;
    std::uint64_t tex_scale_cache_bytes = 0;
    double tex_scale_upload_us = 0.0;
    bool driver_vsync = false;
    bool display_on = false;
};

void PresentDisplay(bool flush_pending = true);
void PresentPausedFrame();
void SetInternalResolution(std::uint32_t scale);
[[nodiscard]] std::uint32_t GetInternalResolution();
void SetAspectMode(int mode);
void SetWidescreenExtraCols(int extra_cols);
void SetWidescreenMode(int extra_cols, bool automatic);
[[nodiscard]] int ResolveWidescreenExtraCols(int width, int height, float base_aspect) noexcept;
[[nodiscard]] int GetWidescreenExtraCols();
void SetPresentLinearFilter(bool linear);
void SetPresentShader(int preset);
void SetOutputFilter(int mode);
void SetPostFilter(int mode);
void SetPostAaMode(int mode);
void SetDisplayEffect(int mode);
void SetTexturePolicy(int mode);
void SetDitherMode(int mode);
void SetColor24Bit(bool enabled);
void SetChromaSmoothing(bool enabled);
void SetAntiAliasMode(int mode);
[[nodiscard]] int GetAntiAliasMode();
void SetTextureFilter(int mode);
void SetTexture3DFilter(int mode);
void SetTextureScale(int scale);
void RegisterPostFilters() noexcept;
void RegisterTextureUpscaler() noexcept;
[[nodiscard]] int GetTextureScale();
void SetTextureScaleAlgo(int algo);
[[nodiscard]] int GetTextureScaleAlgo();
void SetTextureScaleCacheBudgetBytes(std::uint64_t budget_bytes);
[[nodiscard]] std::uint64_t GetTextureScaleCacheBudgetBytes();
void SetFlashReduction(bool enabled);
[[nodiscard]] float GetFlashDampAlpha();
[[nodiscard]] DisplayViewport GetDisplayViewport();
[[nodiscard]] psx::FrameInfo GetFrameInfo();
[[nodiscard]] const char* GetGpuDriverName();
void SetVsyncMode(int mode);
void SetDebugShowVram(bool show);
[[nodiscard]] VideoStats GetVideoStats();
void ResetGpuForSoftReset();
[[nodiscard]] bool ReadCanonicalVram16(std::span<std::uint8_t> vram_out);
[[nodiscard]] bool CaptureVramAndGpuSnapshot(std::vector<std::uint8_t>& vram_out,
                                             std::vector<std::uint8_t>& gpu_out);
[[nodiscard]] bool RestoreVramAndGpuSnapshot(std::span<const std::uint8_t> vram_in,
                                             std::span<const std::uint8_t> gpu_in);
unsigned char* AllocVramDump(int& width, int& height);
unsigned char* AllocCapturedFrame(int& width, int& height);
unsigned char* AllocCapturedCompositeFrame(int& width, int& height);
unsigned char* AllocCapturedPresentFrame(int width, int height);

class IOverlayHooks
{
public:
    virtual ~IOverlayHooks() = default;

    virtual void OnInit(SDL_Window* window, SDL_GPUDevice* device) = 0;
    virtual void OnPrepare(SDL_GPUCommandBuffer* cmd) = 0;
    virtual void OnRender(SDL_GPUCommandBuffer* cmd, SDL_GPURenderPass* pass) = 0;
    virtual void OnFrame() = 0;
    virtual void OnDestroy() = 0;
};

void SetOverlayHooks(IOverlayHooks* hooks);

class CSDL3Video final : public psx::IVideo
{
public:
    void Present(bool flush_pending = true);

    [[nodiscard]] std::uint64_t PresentCount() const noexcept { return m_presents; }

    void Reset() override;
    void HardReset() override;
    void DisplayEnable(bool on) override;
    void DisplayArea(unsigned int x, unsigned int y) override;
    void DisplayHorizontalRange(unsigned int start, unsigned int end) override;
    void DisplayVerticalRange(unsigned int start, unsigned int end) override;
    void SetDisplayMode(const psx::VideoDisplayMode& mode) override;
    void SetTexpageMode(const psx::VideoTexpageMode& mode) override;
    void SetTextureWindow(unsigned int mask_x, unsigned int mask_y, unsigned int off_x,
                          unsigned int off_y) override;
    void SetAreaStart(int x, int y) override;
    void SetAreaEnd(int x, int y) override;
    void SetOffset(int x, int y) override;
    void SetMask(int set_mask, int check_mask) override;
    void ClearImage(const psx::VideoRect& rect, std::uint8_t r, std::uint8_t g,
                    std::uint8_t b) override;
    void LoadImage(const psx::VideoRect& rect, const std::uint32_t* pixels) override;
    void StoreImage(const psx::VideoRect& rect, std::uint32_t* pixels) override;
    void MoveImage(const psx::VideoRect& rect, unsigned int dst_x, unsigned int dst_y) override;
    int PushPrim(const std::uint32_t* packets, int max_len) override;
    void FlushBuffer() override;
    int ExequeSync() override;

    [[nodiscard]] psx::FrameInfo GetFrameInfo() const override;
    [[nodiscard]] bool CaptureSnapshot(std::vector<std::uint8_t>& vram_out,
                                       std::vector<std::uint8_t>& gpu_out) override;
    [[nodiscard]] bool RestoreSnapshot(std::span<const std::uint8_t> vram_in,
                                       std::span<const std::uint8_t> gpu_in) override;

private:
    std::uint64_t m_presents = 0;
};

[[nodiscard]] CSDL3Video& DefaultVideo() noexcept;

} // namespace frontend
