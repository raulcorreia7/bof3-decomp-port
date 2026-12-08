#include "psx/backend.h"

#include "psx/console.h"
#include "psx/spu.h"

#include "core/log.h"
#include <psyz/audio.h>
#include <psyz/input.h>
#include <psyz/overlay.h>
#include <psyz/overlay_sdl3.h>
#include <psyz/overlay_sdl3_gpu.h>
#include <psyz/spu.h>
#include <psyz/system.h>
#include <psyz/video.h>

#include <array>
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <span>
#include <vector>

// NOLINTBEGIN(bugprone-reserved-identifier,readability-identifier-naming)
extern "C"
{
    std::intptr_t VSyncCallbacks(int ch, void (*f)());
    int GetVideoMode(void);
    void Psyz_SpuFlushCdRing(void);
    std::size_t Psyz_SpuSnapshotSize(void);
    int Psyz_SpuCaptureSnapshot(void* dst, std::size_t size);
    int Psyz_SpuRestoreSnapshot(const void* src, std::size_t size);
}

// NOLINTEND(bugprone-reserved-identifier,readability-identifier-naming)

namespace psx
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
    ActiveConsole()->events.SetVideoModeSource([]() -> std::int32_t { return GetVideoMode(); });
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

bool CaptureSpuSnapshot(std::vector<std::uint8_t>& spu_out)
{
    const std::size_t size = Psyz_SpuSnapshotSize();
    spu_out.clear();
    spu_out.resize(size);
    if (Psyz_SpuCaptureSnapshot(spu_out.data(), spu_out.size()) == 0)
    {
        spu_out.clear();
        return false;
    }
    return true;
}

bool RestoreSpuSnapshot(std::span<const std::uint8_t> spu_in)
{
    return Psyz_SpuRestoreSnapshot(spu_in.data(), spu_in.size()) != 0;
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

std::uint32_t GetInternalResolution()
{
    return Psyz_VideoGetInternalResolution();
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

OverlayGpuInitFn SetOverlayGpuInitCallback(OverlayGpuInitFn callback)
{
    return Psyz_OverlayInit_SDL3GPU(callback);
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

OverlayDestroyFn SetOverlayDestroyCallback(OverlayDestroyFn callback)
{
    return Psyz_OverlayDestroyCB(callback);
}

void SetSpuWriteObserver(SpuWriteObserverFn observer)
{
    SetGlobalSpuWriteObserver(observer);
}

}

// NOLINTBEGIN(readability-identifier-naming,cert-dcl50-cpp)
extern "C" void psyz_log(unsigned int level, const char* file, unsigned int line, const char* func,
                         const char* fmt, ...)
{
    core::LogLevel mapped = core::LogLevel::Error;
    if (level == 0U)
    {
        mapped = core::LogLevel::Debug;
    }
    else if (level == 1U)
    {
        mapped = core::LogLevel::Info;
    }
    else if (level == 2U)
    {
        mapped = core::LogLevel::Warn;
    }
    if (mapped > core::Log::GetLevel())
    {
        return;
    }
    constexpr std::size_t kLogBufSize = 1024U;
    std::array<char, kLogBufSize> buf{};
    va_list args;
    va_start(args, fmt);
    const int n = std::vsnprintf(buf.data(), buf.size(), fmt, args);
    va_end(args);
    if (n < 0)
    {
        buf[0] = '\0';
    }
    const char* safe_file = file != nullptr ? file : "";
    const char* safe_func = func != nullptr ? func : "";
    core::Log::Print(mapped, "psyz", "[{}:{}][{}] {}", safe_file, line, safe_func, buf.data());
}

// NOLINTEND(readability-identifier-naming,cert-dcl50-cpp)
