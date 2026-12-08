#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

struct SDL_GPUCommandBuffer;
struct SDL_GPUDevice;
struct SDL_GPURenderPass;
struct SDL_Window;
union SDL_Event;

namespace psx
{

inline constexpr std::size_t kPadBufferSize = 34;
inline constexpr std::size_t kCanonicalVramWidth = 1024U;
inline constexpr std::size_t kCanonicalVramHeight = 512U;
inline constexpr std::size_t kCanonicalVramBytes =
    kCanonicalVramWidth * kCanonicalVramHeight * sizeof(std::uint16_t);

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
};

struct AudioStats
{
    float ring_fill_ms = 0.0F;
    float ring_fill_pct = 0.0F;
    float hardware_period_ms = 0.0F;
    float total_latency_ms = 0.0F;
    float drc_ratio = 1.0F;
    float spu_pull_us = 0.0F;
    std::uint32_t device_sample_rate = 0;
    std::uint32_t underruns = 0;
    std::uint32_t overflows = 0;
    std::uint32_t active_voices = 0;
};

using OverlayGpuInitFn = void (*)(SDL_Window* window, SDL_GPUDevice* device);
using OverlayGpuPrepareFn = void (*)(SDL_GPUCommandBuffer* cmd);
using OverlayGpuRenderFn = void (*)(SDL_GPUCommandBuffer* cmd, SDL_GPURenderPass* pass);
using OverlayFrameFn = void (*)();
using OverlaySdlEventFn = void (*)(const SDL_Event* event);
using OverlayDestroyFn = void (*)();
using SpuWriteObserverFn = void (*)(std::uint32_t reg_offset, std::uint16_t value);

void SetWindowTitle(const char* title);
void SetHeadlessMode(bool headless);
void InitAudio();
void InitSpu();
void PullSpuSamples(std::int16_t* dst, int frames);
void FlushSpuCdRing();
void SetAudioVolume(float volume);
void SetAudioMusicVolume(float volume);
void SetAudioSfxVolume(float volume);
void SetAudioLatencyTargetMs(int target_ms);
void SetAudioMuted(bool muted);
void SetAudioOutputMuted(bool muted);
[[nodiscard]] bool IsAudioOutputMuted();
void SetAudioPaused(bool paused);
[[nodiscard]] bool IsAudioPaused();
[[nodiscard]] AudioStats GetAudioStats();
[[nodiscard]] bool IsPalVideoMode();
void PresentVBlank();
void PresentDisplay();
void PresentPausedFrame();
void SetInternalResolution(std::uint32_t scale);
[[nodiscard]] std::uint32_t GetInternalResolution();
void SetFullscreen(bool fullscreen);
[[nodiscard]] bool IsFullscreen();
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
inline constexpr int kVsyncAuto = 0;
inline constexpr int kVsyncOff = 1;
inline constexpr int kVsyncOn = 2;
inline constexpr int kVsyncLimitless = 3;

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

void SetVsyncMode(int mode);
void SetDebugShowVram(bool show);
[[nodiscard]] VideoStats GetVideoStats();
[[nodiscard]] bool IsWindowFocused();
[[nodiscard]] bool QuitRequested();
void RequestQuit();
void ShutdownPlatform();
void ResetGpuForSoftReset();
[[nodiscard]] bool ReadCanonicalVram16(std::span<std::uint8_t> vram_out);
[[nodiscard]] bool CaptureVramAndGpuSnapshot(std::vector<std::uint8_t>& vram_out,
                                             std::vector<std::uint8_t>& gpu_out);
[[nodiscard]] bool RestoreVramAndGpuSnapshot(std::span<const std::uint8_t> vram_in,
                                             std::span<const std::uint8_t> gpu_in);
[[nodiscard]] bool CaptureSpuSnapshot(std::vector<std::uint8_t>& spu_out);
[[nodiscard]] bool RestoreSpuSnapshot(std::span<const std::uint8_t> spu_in);
unsigned char* AllocVramDump(int& width, int& height);
unsigned char* AllocCapturedFrame(int& width, int& height);
unsigned char* AllocCapturedCompositeFrame(int& width, int& height);
void SetPadBuffer(int port, std::span<const char> buffer);
void SetVSyncHook(void (*callback)());
void SetVSyncChannelCallback(int channel, void (*callback)());
OverlayGpuInitFn SetOverlayGpuInitCallback(OverlayGpuInitFn callback);
OverlayGpuPrepareFn SetOverlayGpuPrepareCallback(OverlayGpuPrepareFn callback);
OverlayGpuRenderFn SetOverlayGpuRenderCallback(OverlayGpuRenderFn callback);
OverlayFrameFn SetOverlayFrameCallback(OverlayFrameFn callback);
OverlaySdlEventFn SetOverlaySdlEventCallback(OverlaySdlEventFn callback);
OverlayDestroyFn SetOverlayDestroyCallback(OverlayDestroyFn callback);
void SetSpuWriteObserver(SpuWriteObserverFn observer);

}
