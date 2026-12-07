#pragma once

#include <cstddef>
#include <span>

struct SDL_GPUDevice;
struct SDL_Window;
union SDL_Event;

namespace bof3
{

inline constexpr std::size_t kPadBufferSize = 34;

using OverlayGpuInitFn = void (*)(SDL_Window* window, SDL_GPUDevice* device);
using OverlaySdlEventFn = void (*)(const SDL_Event* event);
using OverlayDestroyFn = void (*)();
using SpuWriteObserverFn = void (*)(unsigned int reg_offset, unsigned short value);

void SetWindowTitle(const char* title);
void InitAudio();
void InitSpu();
void PullSpuSamples(short* dst, int frames);
void SetInternalResolution(unsigned scale);
unsigned char* AllocVramDump(int& width, int& height);
unsigned char* AllocCapturedFrame(int& width, int& height);
void SetPadBuffer(int port, std::span<const char> buffer);
void SetVSyncHook(void (*callback)());
void SetVSyncChannelCallback(int channel, void (*callback)());
void SetOverlayGpuInitCallback(OverlayGpuInitFn callback);
OverlaySdlEventFn SetOverlaySdlEventCallback(OverlaySdlEventFn callback);
void SetOverlayDestroyCallback(OverlayDestroyFn callback);
void SetSpuWriteObserver(SpuWriteObserverFn observer);

}
