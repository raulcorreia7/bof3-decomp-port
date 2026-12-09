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

struct VBlankPaceResult
{
    std::uint64_t next_deadline = 0;
    std::uint64_t sleep_ticks = 0;
};

[[nodiscard]] constexpr VBlankPaceResult
AdvanceVBlankDeadline(std::uint64_t now, std::uint64_t deadline, std::uint64_t period) noexcept
{
    if (period == 0 || deadline == 0)
    {
        return {now, 0};
    }
    const std::uint64_t target = deadline + period;
    if (now > target + period)
    {
        return {now, 0};
    }
    if (now >= target)
    {
        return {target, 0};
    }
    return {target, target - now};
}

using OverlayGpuInitFn = void (*)(SDL_Window* window, SDL_GPUDevice* device);
using OverlayGpuPrepareFn = void (*)(SDL_GPUCommandBuffer* cmd);
using OverlayGpuRenderFn = void (*)(SDL_GPUCommandBuffer* cmd, SDL_GPURenderPass* pass);
using OverlayFrameFn = void (*)();
using OverlayDestroyFn = void (*)();
using Gp0PacketObserverFn = void (*)(std::span<const std::uint32_t> words);

void SetGp0PacketObserver(Gp0PacketObserverFn observer) noexcept;

void PresentVBlank();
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
OverlayGpuInitFn SetOverlayGpuInitCallback(OverlayGpuInitFn callback);
OverlayGpuPrepareFn SetOverlayGpuPrepareCallback(OverlayGpuPrepareFn callback);
OverlayGpuRenderFn SetOverlayGpuRenderCallback(OverlayGpuRenderFn callback);
OverlayFrameFn SetOverlayFrameCallback(OverlayFrameFn callback);
OverlayDestroyFn SetOverlayDestroyCallback(OverlayDestroyFn callback);

class IGPU
{
public:
    virtual ~IGPU() = default;

    virtual void PresentVBlank() = 0;
    virtual void PresentDisplay(bool flush_pending = true) = 0;
    virtual void PresentPausedFrame() = 0;
    virtual void SetInternalResolution(std::uint32_t scale) = 0;
    virtual void SetAspectMode(int mode) = 0;
    virtual void SetPresentLinearFilter(bool linear) = 0;
    virtual void SetPresentShader(int preset) = 0;
    virtual void SetDitherMode(int mode) = 0;
    virtual void SetColor24Bit(bool enabled) = 0;
    virtual void SetTexture3DFilter(int mode) = 0;
    virtual void SetFlashReduction(bool enabled) = 0;
    virtual void SetVsyncMode(int mode) = 0;
    virtual void SetDebugShowVram(bool show) = 0;
    [[nodiscard]] virtual VideoStats GetStats() const = 0;
};

class CSDL3GPU final : public IGPU
{
public:
    void PresentVBlank() override { psx::PresentVBlank(); }

    void PresentDisplay(bool flush_pending = true) override { psx::PresentDisplay(flush_pending); }

    void PresentPausedFrame() override { psx::PresentPausedFrame(); }

    void SetInternalResolution(std::uint32_t scale) override { psx::SetInternalResolution(scale); }

    void SetAspectMode(int mode) override { psx::SetAspectMode(mode); }

    void SetPresentLinearFilter(bool linear) override { psx::SetPresentLinearFilter(linear); }

    void SetPresentShader(int preset) override { psx::SetPresentShader(preset); }

    void SetDitherMode(int mode) override { psx::SetDitherMode(mode); }

    void SetColor24Bit(bool enabled) override { psx::SetColor24Bit(enabled); }

    void SetTexture3DFilter(int mode) override { psx::SetTexture3DFilter(mode); }

    void SetFlashReduction(bool enabled) override { psx::SetFlashReduction(enabled); }

    void SetVsyncMode(int mode) override { psx::SetVsyncMode(mode); }

    void SetDebugShowVram(bool show) override { psx::SetDebugShowVram(show); }

    [[nodiscard]] VideoStats GetStats() const override { return psx::GetVideoStats(); }
};

[[nodiscard]] inline IGPU& DefaultGPU() noexcept
{
    static CSDL3GPU s_gpu;
    return s_gpu;
}

}
