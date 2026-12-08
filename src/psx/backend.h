#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

struct SDL_GPUCommandBuffer;
struct SDL_GPUDevice;
struct SDL_GPURenderPass;
struct SDL_Window;
union SDL_Event;

namespace bof3
{

inline constexpr std::size_t kPadBufferSize = 34;

using OverlayGpuInitFn = void (*)(SDL_Window* window, SDL_GPUDevice* device);
using OverlayGpuRenderFn = void (*)(SDL_GPUCommandBuffer* cmd, SDL_GPURenderPass* pass);
using OverlayFrameFn = void (*)();
using OverlaySdlEventFn = void (*)(const SDL_Event* event);
using OverlayDestroyFn = void (*)();
using SpuWriteObserverFn = void (*)(std::uint32_t reg_offset, std::uint16_t value);

void SetWindowTitle(const char* title);
void InitAudio();
void InitSpu();
void PullSpuSamples(std::int16_t* dst, int frames);
void FlushSpuCdRing();
[[nodiscard]] bool IsPalVideoMode();
void PresentVBlank();
void SetInternalResolution(std::uint32_t scale);
unsigned char* AllocVramDump(int& width, int& height);
unsigned char* AllocCapturedFrame(int& width, int& height);
void SetPadBuffer(int port, std::span<const char> buffer);
void SetVSyncHook(void (*callback)());
void SetVSyncChannelCallback(int channel, void (*callback)());
void SetOverlayGpuInitCallback(OverlayGpuInitFn callback);
OverlayGpuRenderFn SetOverlayGpuRenderCallback(OverlayGpuRenderFn callback);
OverlayFrameFn SetOverlayFrameCallback(OverlayFrameFn callback);
OverlaySdlEventFn SetOverlaySdlEventCallback(OverlaySdlEventFn callback);
void SetOverlayDestroyCallback(OverlayDestroyFn callback);
void SetSpuWriteObserver(SpuWriteObserverFn observer);

}
