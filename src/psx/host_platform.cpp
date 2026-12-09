#include "psx/host_platform.h"

#include "psx/audio.h"

#include "core/log.h"
#include "core/raii.h"
#include "platform/platform.h"
#include <SDL3/SDL.h>
#include <psyz/input.h>
#include <psyz/overlay_sdl3.h>
#include <psyz/system.h>

#include <array>
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <span>

namespace psx::gpu_detail
{
bool InitGpuDevice(SDL_Window* window, bool headless);
void ShutdownGpuDevice();
void ResetGpuState();
void GpuNotifyWindowResized(int width, int height);
void GpuNotifyDisplayChanged();
void GpuPrepareForSurfaceChange();
}

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    std::intptr_t VSyncCallbacks(int ch, void (*f)());
    long GetVideoMode(void);
}

// NOLINTEND(readability-identifier-naming)

namespace psx
{
namespace
{
constexpr int kDefaultWindowWidth = 1280;
constexpr int kDefaultWindowHeight = 960;
constexpr std::size_t kTitleCapacity = 256U;
constexpr float kRoundHalf = 0.5F;

struct EventSlot
{
    HostEventFn fn = nullptr;
    void* userdata = nullptr;
};

struct SdlWindowDeleter
{
    void operator()(SDL_Window* win) const noexcept
    {
        if (win != nullptr)
        {
            SDL_DestroyWindow(win);
        }
    }
};

using UniqueWindow = core::UniqueHandle<SDL_Window, SdlWindowDeleter>;

struct HostPlatformState
{
    UniqueWindow window;
    bool initialized = false;
    bool init_ok = false;
    bool headless_mode = false;
    bool window_visible = false;
    bool fullscreen = false;
    bool pending_fullscreen = false;
    bool fullscreen_dirty = false;
    bool event_watch_installed = false;
    int win_w = kDefaultWindowWidth;
    int win_h = kDefaultWindowHeight;
    std::array<char, kTitleCapacity> title{"PSY-Z"};

    SDL_AtomicInt quit_requested{0};
    SDL_AtomicInt in_background{0};
    SDL_AtomicInt timing_reset{0};
    SDL_AtomicInt resume_audio{0};

    std::array<EventSlot, static_cast<std::size_t>(HostEventPriority::Count)> listeners{};
    OverlaySdlEventFn legacy_event_cb = nullptr;
};

HostPlatformState s_host;

void ApplyFullscreenState(bool fullscreen)
{
    s_host.fullscreen = fullscreen;
    if (!s_host.window)
    {
        return;
    }
    if (!SDL_SetWindowFullscreen(s_host.window.get(), s_host.fullscreen))
    {
        s_host.fullscreen = !s_host.fullscreen;
        return;
    }
    SDL_SyncWindow(s_host.window.get());
    SDL_GetWindowSizeInPixels(s_host.window.get(), &s_host.win_w, &s_host.win_h);
    gpu_detail::GpuNotifyWindowResized(s_host.win_w, s_host.win_h);
}

bool SDLCALL OnAppEvent([[maybe_unused]] void* userdata, SDL_Event* event)
{
    if (event->type == SDL_EVENT_TERMINATING)
    {
        SDL_SetAtomicInt(&s_host.quit_requested, 1);
        SetAudioPaused(true);
    }
    else if (event->type == SDL_EVENT_WILL_ENTER_BACKGROUND ||
             event->type == SDL_EVENT_DID_ENTER_BACKGROUND)
    {
        if (SDL_GetAtomicInt(&s_host.in_background) == 0)
        {
            SDL_SetAtomicInt(&s_host.resume_audio, IsAudioPaused() ? 0 : 1);
        }
        SDL_SetAtomicInt(&s_host.in_background, 1);
        SetAudioPaused(true);
    }
    else if (event->type == SDL_EVENT_DID_ENTER_FOREGROUND)
    {
        SDL_SetAtomicInt(&s_host.in_background, 0);
        SDL_SetAtomicInt(&s_host.timing_reset, 1);
        if (SDL_SetAtomicInt(&s_host.resume_audio, 0) != 0)
        {
            SetAudioPaused(false);
        }
    }
    return true;
}

void HandleSystemEvent(const SDL_Event& event)
{
    switch (event.type)
    {
    case SDL_EVENT_QUIT:
        SDL_SetAtomicInt(&s_host.quit_requested, 1);
        break;
    case SDL_EVENT_WINDOW_RESIZED:
    case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
        if (s_host.window)
        {
            SDL_GetWindowSizeInPixels(s_host.window.get(), &s_host.win_w, &s_host.win_h);
            gpu_detail::GpuNotifyWindowResized(s_host.win_w, s_host.win_h);
        }
        break;
    case SDL_EVENT_WINDOW_DISPLAY_CHANGED:
    case SDL_EVENT_DISPLAY_CURRENT_MODE_CHANGED:
        gpu_detail::GpuNotifyDisplayChanged();
        break;
    case SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED:
        SetHostWindowSizeInPixels(s_host.win_w, s_host.win_h);
        break;
    default:
        break;
    }
}

} // namespace

void SetHostEventListener(HostEventPriority slot, HostEventFn fn, void* userdata) noexcept
{
    const auto idx = static_cast<std::size_t>(slot);
    if (idx < s_host.listeners.size())
    {
        s_host.listeners[idx] = EventSlot{.fn = fn, .userdata = userdata};
    }
}

void PollHostEvents()
{
    SDL_Event event{};
    while (SDL_PollEvent(&event))
    {
        HandleSystemEvent(event);
        for (const EventSlot& listener : s_host.listeners)
        {
            if (listener.fn != nullptr)
            {
                listener.fn(&event, listener.userdata);
            }
        }
        if (s_host.legacy_event_cb != nullptr)
        {
            s_host.legacy_event_cb(&event);
        }
    }
}

bool InitHostVideo(bool headless)
{
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "0");
    if (!SDL_Init(SDL_INIT_VIDEO))
    {
        core::Log::Error("psyz", "SDL_Init: {}", SDL_GetError());
        return false;
    }
    core::SetHighResolutionTimerSlack();
    if (headless)
    {
        s_host.window.reset();
        s_host.window_visible = false;
        return true;
    }
    s_host.window.reset(SDL_CreateWindow(s_host.title.data(), kDefaultWindowWidth,
                                         kDefaultWindowHeight,
                                         SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY));
    if (!s_host.window)
    {
        core::Log::Error("psyz", "SDL_CreateWindow: {}", SDL_GetError());
        return false;
    }
    SDL_SyncWindow(s_host.window.get());
    SDL_GetWindowSizeInPixels(s_host.window.get(), &s_host.win_w, &s_host.win_h);
    s_host.window_visible = true;
    return true;
}

void ShutdownHostPlatform()
{
    if (s_host.event_watch_installed)
    {
        SDL_RemoveEventWatch(OnAppEvent, nullptr);
        s_host.event_watch_installed = false;
    }
    gpu_detail::ShutdownGpuDevice();
    s_host.window.reset();
    s_host.window_visible = false;
    ShutdownAudio();
    SDL_Quit();
    s_host.initialized = false;
    s_host.init_ok = false;
}

bool IsHeadlessMode() noexcept
{
    return s_host.headless_mode;
}

SDL_Window* HostWindow() noexcept
{
    return s_host.window.get();
}

bool IsHostWindowVisible() noexcept
{
    return s_host.window_visible;
}

bool IsHostInBackground() noexcept
{
    return SDL_GetAtomicInt(&s_host.in_background) != 0;
}

bool ConsumeHostTimingReset() noexcept
{
    return SDL_SetAtomicInt(&s_host.timing_reset, 0) != 0;
}

void ApplyPendingHostFullscreen()
{
    if (!s_host.fullscreen_dirty)
    {
        return;
    }
    s_host.fullscreen_dirty = false;
    if (s_host.pending_fullscreen == s_host.fullscreen)
    {
        return;
    }
    gpu_detail::GpuPrepareForSurfaceChange();
    ApplyFullscreenState(s_host.pending_fullscreen);
}

void SetHostWindowSizeInPixels(int width, int height)
{
    if (!s_host.window)
    {
        return;
    }
    s_host.win_w = width;
    s_host.win_h = height;
    float density = SDL_GetWindowPixelDensity(s_host.window.get());
    if (density <= 0.0F)
    {
        density = 1.0F;
    }
    SDL_SetWindowSize(s_host.window.get(),
                      static_cast<int>((static_cast<float>(width) / density) + kRoundHalf),
                      static_cast<int>((static_cast<float>(height) / density) + kRoundHalf));
    gpu_detail::GpuNotifyWindowResized(width, height);
}

void SetHeadlessMode(bool headless)
{
    s_host.headless_mode = headless;
}

void SetFullscreen(bool fullscreen)
{
    if (fullscreen == s_host.pending_fullscreen && !s_host.fullscreen_dirty)
    {
        return;
    }
    s_host.pending_fullscreen = fullscreen;
    s_host.fullscreen_dirty = true;
}

bool IsFullscreen()
{
    return s_host.fullscreen_dirty ? s_host.pending_fullscreen : s_host.fullscreen;
}

bool IsWindowFocused()
{
    if (!s_host.window)
    {
        return true;
    }
    return (SDL_GetWindowFlags(s_host.window.get()) & SDL_WINDOW_INPUT_FOCUS) != 0U;
}

bool QuitRequested()
{
    return SDL_GetAtomicInt(&s_host.quit_requested) != 0;
}

void RequestQuit()
{
    SDL_SetAtomicInt(&s_host.quit_requested, 1);
}

void ShutdownPlatform()
{
    ShutdownHostPlatform();
}

void SetWindowTitle(const char* title)
{
    if (title == nullptr)
    {
        return;
    }
    std::strncpy(s_host.title.data(), title, s_host.title.size() - 1U);
    s_host.title.back() = '\0';
    if (s_host.window)
    {
        SDL_SetWindowTitle(s_host.window.get(), s_host.title.data());
    }
}

OverlaySdlEventFn SetOverlaySdlEventCallback(OverlaySdlEventFn callback)
{
    return Psyz_OverlayEvent_SDL3(callback);
}

bool IsPalVideoMode()
{
    return GetVideoMode() != 0;
}

void SetPadBuffer(int port, std::span<const char> buffer)
{
    static_assert(kPadBufferSize == static_cast<std::size_t>(PSYZ_PAD_BUF_LEN));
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

}

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    bool InitPlatform(void)
    {
        if (psx::s_host.initialized)
        {
            return psx::s_host.init_ok;
        }
        psx::s_host.initialized = true;
        if (!psx::InitHostVideo(psx::s_host.headless_mode))
        {
            return false;
        }
        if (!psx::gpu_detail::InitGpuDevice(psx::s_host.window.get(), psx::s_host.headless_mode))
        {
            return false;
        }
        psx::s_host.event_watch_installed = SDL_AddEventWatch(psx::OnAppEvent, nullptr);
        psx::s_host.init_ok = true;
        if (psx::s_host.window)
        {
            SDL_GetWindowSizeInPixels(psx::s_host.window.get(), &psx::s_host.win_w,
                                      &psx::s_host.win_h);
            psx::gpu_detail::GpuNotifyWindowResized(psx::s_host.win_w, psx::s_host.win_h);
        }
        if (psx::s_host.pending_fullscreen || psx::s_host.fullscreen)
        {
            psx::s_host.fullscreen_dirty = false;
            psx::ApplyFullscreenState(true);
        }
        return true;
    }

    void ResetPlatform(void)
    {
        psx::gpu_detail::ResetGpuState();
        psx::ShutdownHostPlatform();
    }

    void Psyz_SetTitle(const char* str)
    {
        psx::SetWindowTitle(str);
    }

    int Psyz_QuitRequested(void)
    {
        return psx::QuitRequested() ? 1 : 0;
    }

    PsyzOverlayEventCB_SDL3 Psyz_OverlayEvent_SDL3(PsyzOverlayEventCB_SDL3 cb)
    {
        PsyzOverlayEventCB_SDL3 prev = psx::s_host.legacy_event_cb;
        psx::s_host.legacy_event_cb = cb;
        return prev;
    }

#if defined(__GNUC__) || defined(__clang__)
    __attribute__((format(printf, 5, 6)))
#endif
    // NOLINTNEXTLINE(cert-dcl50-cpp)
    void
    psyz_log(unsigned int level, const char* file, unsigned int line, const char* func,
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
}
// NOLINTEND(readability-identifier-naming)
