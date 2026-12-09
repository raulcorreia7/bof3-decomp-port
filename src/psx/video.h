#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

struct SDL_GPUCommandBuffer;
struct SDL_GPUDevice;
struct SDL_GPURenderPass;
struct SDL_Window;

namespace psx
{

inline constexpr std::size_t kCanonicalVramWidth = 1024U;
inline constexpr std::size_t kCanonicalVramHeight = 512U;
inline constexpr std::size_t kCanonicalVramBytes =
    kCanonicalVramWidth * kCanonicalVramHeight * sizeof(std::uint16_t);

inline constexpr int kVsyncAuto = 0;
inline constexpr int kVsyncOff = 1;
inline constexpr int kVsyncOn = 2;
inline constexpr int kVsyncLimitless = 3;

struct DisplayViewport
{
    int x = 0;
    int y = 0;
    int w = 0;
    int h = 0;
    int disp_w = 320;
    int disp_h = 240;
};

struct FrameInfo
{
    int display_x = 0;
    int display_y = 0;
    int display_w = 320;
    int display_h = 240;
    bool color_24bit = false;
    bool display_on = false;
    std::uint64_t vsync = 0;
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
    bool driver_vsync = false;
    bool display_on = false;
};

using Gp0PacketObserverFn = void (*)(std::span<const std::uint32_t> words);

void SetGp0PacketObserver(Gp0PacketObserverFn observer) noexcept;

void PresentDisplay(bool flush_pending = true);
void PresentPausedFrame();
void SetInternalResolution(std::uint32_t scale);
[[nodiscard]] std::uint32_t GetInternalResolution();
void SetAspectMode(int mode);
void SetPresentLinearFilter(bool linear);
void SetPresentShader(int preset);
void SetDitherMode(int mode);
void SetColor24Bit(bool enabled);
void SetTexture3DFilter(int mode);
void SetFlashReduction(bool enabled);
[[nodiscard]] float GetFlashDampAlpha();
[[nodiscard]] DisplayViewport GetDisplayViewport();
[[nodiscard]] FrameInfo GetFrameInfo();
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

class IVideo
{
public:
    virtual ~IVideo() = default;

    virtual void Present(bool flush_pending = true) = 0;
    virtual void Reset() = 0;
    [[nodiscard]] virtual FrameInfo GetFrameInfo() const = 0;
    [[nodiscard]] virtual bool CaptureSnapshot(std::vector<std::uint8_t>& vram_out,
                                               std::vector<std::uint8_t>& gpu_out) = 0;
    [[nodiscard]] virtual bool RestoreSnapshot(std::span<const std::uint8_t> vram_in,
                                               std::span<const std::uint8_t> gpu_in) = 0;
};

class CSDL3Video final : public IVideo
{
public:
    void Present(bool flush_pending = true) override { psx::PresentDisplay(flush_pending); }

    void Reset() override { psx::ResetGpuForSoftReset(); }

    [[nodiscard]] FrameInfo GetFrameInfo() const override { return psx::GetFrameInfo(); }

    [[nodiscard]] bool CaptureSnapshot(std::vector<std::uint8_t>& vram_out,
                                       std::vector<std::uint8_t>& gpu_out) override
    {
        return psx::CaptureVramAndGpuSnapshot(vram_out, gpu_out);
    }

    [[nodiscard]] bool RestoreSnapshot(std::span<const std::uint8_t> vram_in,
                                       std::span<const std::uint8_t> gpu_in) override
    {
        return psx::RestoreVramAndGpuSnapshot(vram_in, gpu_in);
    }
};

[[nodiscard]] inline IVideo& DefaultVideo() noexcept
{
    static CSDL3Video s_video;
    return s_video;
}

} // namespace psx
