#include "window_state.h"

#include "psx/backend.h"

#include "engine/options.h"
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_gpu.h>
#include <SDL3/SDL_rect.h>
#include <SDL3/SDL_stdinc.h>
#include <SDL3/SDL_video.h>

#include <algorithm>
#include <array>
#include <filesystem>
#include <utility>

namespace engine
{
namespace
{
constexpr int kMinWindowWidth = 320;
constexpr int kMinWindowHeight = 240;
constexpr int kSettleFrames = 30;
constexpr int kMaxWidthPercent = 65;
constexpr int kMaxHeightPercent = 70;
constexpr int kPercentBase = 100;

struct Size
{
    int w;
    int h;
};

constexpr Size kPresetLarge{960, 720};
constexpr Size kPresetMedium{800, 600};
constexpr Size kPresetSmall{640, 480};
constexpr std::array<Size, 3> kWindowPresets = {kPresetLarge, kPresetMedium, kPresetSmall};

struct WindowState
{
    std::filesystem::path settings_file;
    unsigned saved_w = 0;
    unsigned saved_h = 0;
    SDL_Window* window = nullptr;
    int last_saved_w = 0;
    int last_saved_h = 0;
    int pending_w = 0;
    int pending_h = 0;
    int settle_frames = 0;
    bool installed = false;
    bool initialized = false;
    bool dirty = false;
    psx::OverlayGpuInitFn prev_init_cb = nullptr;
    psx::OverlaySdlEventFn prev_event_cb = nullptr;
    psx::OverlayDestroyFn prev_destroy_cb = nullptr;
};

WindowState s_window;

bool QueryUsableBounds(SDL_Window* window, SDL_Rect& usable)
{
    SDL_DisplayID display = window != nullptr ? SDL_GetDisplayForWindow(window) : 0;
    if (display == 0)
    {
        display = SDL_GetPrimaryDisplay();
    }
    return display != 0 && SDL_GetDisplayUsableBounds(display, &usable);
}

Size ChooseDefaultSize(SDL_Window* window)
{
    SDL_Rect usable{};
    if (!QueryUsableBounds(window, usable) || usable.w <= 0 || usable.h <= 0)
    {
        return kPresetMedium;
    }
    const int max_w = (usable.w * kMaxWidthPercent) / kPercentBase;
    const int max_h = (usable.h * kMaxHeightPercent) / kPercentBase;
    for (const Size preset : kWindowPresets)
    {
        if (preset.w <= max_w && preset.h <= max_h)
        {
            return preset;
        }
    }
    return kPresetSmall;
}

Size ClampToDisplay(SDL_Window* window, int width, int height)
{
    int w = std::max(width, kMinWindowWidth);
    int h = std::max(height, kMinWindowHeight);
    SDL_Rect usable{};
    if (QueryUsableBounds(window, usable) && usable.w >= kMinWindowWidth &&
        usable.h >= kMinWindowHeight)
    {
        w = std::min(w, usable.w);
        h = std::min(h, usable.h);
    }
    return {w, h};
}

void ApplyInitialWindowSize(SDL_Window* window)
{
    if (window == nullptr || s_window.initialized)
    {
        return;
    }
    s_window.window = window;
    s_window.initialized = true;

    const bool has_saved = s_window.saved_w >= static_cast<unsigned>(kMinWindowWidth) &&
                           s_window.saved_h >= static_cast<unsigned>(kMinWindowHeight);
    const Size target = has_saved ? ClampToDisplay(window, static_cast<int>(s_window.saved_w),
                                                   static_cast<int>(s_window.saved_h))
                                  : ChooseDefaultSize(window);

    SDL_SetWindowSize(window, target.w, target.h);
    SDL_SetWindowPosition(window, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED);
    s_window.last_saved_w = target.w;
    s_window.last_saved_h = target.h;
    s_window.pending_w = target.w;
    s_window.pending_h = target.h;
    s_window.dirty = false;
}

bool IsNormalWindow(SDL_Window* window)
{
    if (window == nullptr)
    {
        return false;
    }
    const SDL_WindowFlags flags = SDL_GetWindowFlags(window);
    return (flags & (SDL_WINDOW_HIDDEN | SDL_WINDOW_FULLSCREEN | SDL_WINDOW_MAXIMIZED |
                     SDL_WINDOW_MINIMIZED)) == 0;
}

void RecordResize(SDL_Window* window, int w, int h)
{
    if (!s_window.initialized || window != s_window.window || !IsNormalWindow(window))
    {
        return;
    }
    int cur_w = 0;
    int cur_h = 0;
    if (SDL_GetWindowSize(window, &cur_w, &cur_h) && (cur_w != w || cur_h != h))
    {
        return;
    }
    if (w < kMinWindowWidth || h < kMinWindowHeight)
    {
        return;
    }
    if (w == s_window.last_saved_w && h == s_window.last_saved_h)
    {
        s_window.dirty = false;
        return;
    }
    s_window.pending_w = w;
    s_window.pending_h = h;
    s_window.settle_frames = kSettleFrames;
    s_window.dirty = true;
}

void OnGpuInit(SDL_Window* window, SDL_GPUDevice* device)
{
    if (s_window.prev_init_cb != nullptr)
    {
        s_window.prev_init_cb(window, device);
    }
    ApplyInitialWindowSize(window);
}

void OnSdlEvent(const SDL_Event* event)
{
    if (s_window.prev_event_cb != nullptr)
    {
        s_window.prev_event_cb(event);
    }
    if (event == nullptr)
    {
        return;
    }
    if (event->type == SDL_EVENT_WINDOW_RESIZED)
    {
        SDL_Window* window = SDL_GetWindowFromID(event->window.windowID);
        RecordResize(window, event->window.data1, event->window.data2);
    }
    else if (event->type == SDL_EVENT_QUIT || event->type == SDL_EVENT_WINDOW_CLOSE_REQUESTED)
    {
        FlushWindowState();
    }
}

void OnDestroy()
{
    FlushWindowState();
    if (s_window.prev_destroy_cb != nullptr)
    {
        s_window.prev_destroy_cb();
    }
}

}

void InstallWindowState(std::filesystem::path settings_file, unsigned saved_w, unsigned saved_h)
{
    s_window = WindowState{
        .settings_file = std::move(settings_file),
        .saved_w = saved_w,
        .saved_h = saved_h,
        .installed = true,
    };
    s_window.prev_init_cb = psx::SetOverlayGpuInitCallback(OnGpuInit);
    s_window.prev_event_cb = psx::SetOverlaySdlEventCallback(OnSdlEvent);
    s_window.prev_destroy_cb = psx::SetOverlayDestroyCallback(OnDestroy);
}

void PollWindowState()
{
    if (!s_window.installed)
    {
        return;
    }
    if (!s_window.initialized)
    {
        int count = 0;
        if (SDL_Window** windows = SDL_GetWindows(&count))
        {
            if (count > 0 && windows[0] != nullptr)
            {
                ApplyInitialWindowSize(windows[0]);
            }
            SDL_free(static_cast<void*>(windows));
        }
    }
    if (s_window.dirty && --s_window.settle_frames <= 0)
    {
        FlushWindowState();
    }
}

void FlushWindowState()
{
    if (!s_window.dirty || s_window.settings_file.empty())
    {
        return;
    }
    if (SaveWindowSize(s_window.settings_file, static_cast<unsigned>(s_window.pending_w),
                       static_cast<unsigned>(s_window.pending_h)))
    {
        s_window.last_saved_w = s_window.pending_w;
        s_window.last_saved_h = s_window.pending_h;
        s_window.dirty = false;
    }
}

}
