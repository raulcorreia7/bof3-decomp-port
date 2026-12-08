#include "psx/backend.h"

#include <psyz/audio.h>
#include <psyz/input.h>
#include <psyz/overlay.h>
#include <psyz/overlay_sdl3.h>
#include <psyz/overlay_sdl3_gpu.h>
#include <psyz/spu.h>
#include <psyz/system.h>
#include <psyz/video.h>

#include <cstddef>
#include <cstdint>
#include <span>

// NOLINTBEGIN(bugprone-reserved-identifier,readability-identifier-naming)
extern "C"
{
    int VSyncCallbacks(int ch, void (*f)());
    int GetVideoMode(void);
    void Psyz_SpuFlushCdRing(void);
    void __real_Psyz_SpuWrite(unsigned int reg_offset, unsigned short value);
    void __wrap_Psyz_SpuWrite(unsigned int reg_offset, unsigned short value);
}

// NOLINTEND(bugprone-reserved-identifier,readability-identifier-naming)

namespace
{
bof3::SpuWriteObserverFn s_spu_observer = nullptr;
}

// NOLINTBEGIN(bugprone-reserved-identifier,readability-identifier-naming)
extern "C" void __wrap_Psyz_SpuWrite(unsigned int reg_offset, unsigned short value)
{
    if (s_spu_observer != nullptr)
    {
        s_spu_observer(reg_offset, value);
    }
    __real_Psyz_SpuWrite(reg_offset, value);
}

// NOLINTEND(bugprone-reserved-identifier,readability-identifier-naming)

namespace bof3
{

static_assert(kPadBufferSize == static_cast<std::size_t>(PSYZ_PAD_BUF_LEN));

void SetWindowTitle(const char* title)
{
    Psyz_SetTitle(title);
}

void InitAudio()
{
    Psyz_AudioInit();
}

void InitSpu()
{
    Psyz_SpuInit();
}

void PullSpuSamples(std::int16_t* dst, int frames)
{
    Psyz_SpuPullSamples(dst, frames);
}

void FlushSpuCdRing()
{
    Psyz_SpuFlushCdRing();
}

bool IsPalVideoMode()
{
    return GetVideoMode() != 0;
}

void PresentVBlank()
{
    Psyz_VideoVSync(0);
}

void SetInternalResolution(std::uint32_t scale)
{
    Psyz_VideoSetInternalResolution(scale);
}

unsigned char* AllocVramDump(int& width, int& height)
{
    return Psyz_VideoAllocVramDump(&width, &height);
}

unsigned char* AllocCapturedFrame(int& width, int& height)
{
    return Psyz_VideoAllocCapturedFrame(&width, &height);
}

void SetPadBuffer(int port, std::span<const char> buffer)
{
    Psyz_PadsSet(port, buffer.data(), static_cast<int>(buffer.size()));
}

void SetVSyncHook(void (*callback)())
{
    Psyz_SetVSyncCb(callback);
}

void SetVSyncChannelCallback(int channel, void (*callback)())
{
    VSyncCallbacks(channel, callback);
}

void SetOverlayGpuInitCallback(OverlayGpuInitFn callback)
{
    Psyz_OverlayInit_SDL3GPU(callback);
}

OverlayGpuRenderFn SetOverlayGpuRenderCallback(OverlayGpuRenderFn callback)
{
    return Psyz_OverlayRender_SDL3GPU(callback);
}

OverlayFrameFn SetOverlayFrameCallback(OverlayFrameFn callback)
{
    return Psyz_OverlayFrameCB(callback);
}

OverlaySdlEventFn SetOverlaySdlEventCallback(OverlaySdlEventFn callback)
{
    return Psyz_OverlayEvent_SDL3(callback);
}

void SetOverlayDestroyCallback(OverlayDestroyFn callback)
{
    Psyz_OverlayDestroyCB(callback);
}

void SetSpuWriteObserver(SpuWriteObserverFn observer)
{
    s_spu_observer = observer;
}

}
