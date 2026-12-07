// Monitor-aware default window sizing and resize persistence via PsyZ's SDL3 hooks.
#include "window_state.h"

#include "core/options.h"

#include <SDL3/SDL_events.h>
#include <SDL3/SDL_rect.h>
#include <SDL3/SDL_stdinc.h>
#include <SDL3/SDL_video.h>
#include <psyz/overlay.h>
#include <psyz/overlay_sdl3.h>
#include <psyz/overlay_sdl3_gpu.h>

#include <algorithm>
#include <array>
#include <filesystem>
#include <utility>

namespace bof3 {

namespace {

constexpr int kMinWindowWidth = 320;
constexpr int kMinWindowHeight = 240;
constexpr int kSettleFrames = 30;  // debounce saves while the user is dragging a window edge

struct Size {
    int w;
    int h;
};

struct State {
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
};

State g_state;

bool QueryUsableBounds(SDL_Window* window, SDL_Rect& usable) {
    SDL_DisplayID display = window ? SDL_GetDisplayForWindow(window) : 0;
    if (display == 0) {
        display = SDL_GetPrimaryDisplay();
    }
    return display != 0 && SDL_GetDisplayUsableBounds(display, &usable);
}

// Picks the largest comfortable 4:3 preset that stays well under the monitor's usable area.
Size ChooseDefaultSize(SDL_Window* window) {
    constexpr std::array<Size, 3> kPresets = {{{960, 720}, {800, 600}, {640, 480}}};
    SDL_Rect usable{};
    if (!QueryUsableBounds(window, usable) || usable.w <= 0 || usable.h <= 0) {
        return {800, 600};
    }
    const int max_w = (usable.w * 65) / 100;
    const int max_h = (usable.h * 70) / 100;
    for (const Size preset : kPresets) {
        if (preset.w <= max_w && preset.h <= max_h) {
            return preset;
        }
    }
    return {640, 480};
}

Size ClampToDisplay(SDL_Window* window, int width, int height) {
    int w = std::max(width, kMinWindowWidth);
    int h = std::max(height, kMinWindowHeight);
    SDL_Rect usable{};
    if (QueryUsableBounds(window, usable) && usable.w >= kMinWindowWidth &&
        usable.h >= kMinWindowHeight) {
        w = std::min(w, usable.w);
        h = std::min(h, usable.h);
    }
    return {w, h};
}

void ApplyInitialWindowSize(SDL_Window* window) {
    if (!window || g_state.initialized) {
        return;
    }
    g_state.window = window;
    g_state.initialized = true;

    const bool has_saved = g_state.saved_w >= static_cast<unsigned>(kMinWindowWidth) &&
                           g_state.saved_h >= static_cast<unsigned>(kMinWindowHeight);
    const Size target = has_saved ? ClampToDisplay(window, static_cast<int>(g_state.saved_w),
                                                   static_cast<int>(g_state.saved_h))
                                  : ChooseDefaultSize(window);

    SDL_SetWindowSize(window, target.w, target.h);
    SDL_SetWindowPosition(window, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED);
    g_state.last_saved_w = target.w;
    g_state.last_saved_h = target.h;
    g_state.pending_w = target.w;
    g_state.pending_h = target.h;
    g_state.dirty = false;
}

bool IsNormalWindow(SDL_Window* window) {
    if (!window) {
        return false;
    }
    const SDL_WindowFlags flags = SDL_GetWindowFlags(window);
    return (flags & (SDL_WINDOW_HIDDEN | SDL_WINDOW_FULLSCREEN | SDL_WINDOW_MAXIMIZED |
                     SDL_WINDOW_MINIMIZED)) == 0;
}

void RecordResize(SDL_Window* window, int w, int h) {
    if (!g_state.initialized || window != g_state.window || !IsNormalWindow(window)) {
        return;
    }
    int cur_w = 0;
    int cur_h = 0;
    if (SDL_GetWindowSize(window, &cur_w, &cur_h) && (cur_w != w || cur_h != h)) {
        return;  // ignore stale queued resize events from initial window creation
    }
    if (w < kMinWindowWidth || h < kMinWindowHeight) {
        return;
    }
    if (w == g_state.last_saved_w && h == g_state.last_saved_h) {
        g_state.dirty = false;
        return;
    }
    g_state.pending_w = w;
    g_state.pending_h = h;
    g_state.settle_frames = kSettleFrames;
    g_state.dirty = true;
}

void OnGpuInit(SDL_Window* window, SDL_GPUDevice* /*device*/) {
    ApplyInitialWindowSize(window);
}

void OnSdlEvent(const SDL_Event* event) {
    if (!event) {
        return;
    }
    if (event->type == SDL_EVENT_WINDOW_RESIZED) {
        SDL_Window* window = SDL_GetWindowFromID(event->window.windowID);
        RecordResize(window, event->window.data1, event->window.data2);
    } else if (event->type == SDL_EVENT_QUIT || event->type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) {
        FlushWindowState();
    }
}

}  // namespace

void InstallWindowState(std::filesystem::path settings_file, unsigned saved_w, unsigned saved_h) {
    g_state = State{
        .settings_file = std::move(settings_file),
        .saved_w = saved_w,
        .saved_h = saved_h,
        .installed = true,
    };
    Psyz_OverlayInit_SDL3GPU(OnGpuInit);
    Psyz_OverlayEvent_SDL3(OnSdlEvent);
    Psyz_OverlayDestroyCB(FlushWindowState);
}

void PollWindowState() {
    if (!g_state.installed) {
        return;
    }
    if (!g_state.initialized) {
        int count = 0;
        if (SDL_Window** windows = SDL_GetWindows(&count)) {
            if (count > 0 && windows[0]) {
                ApplyInitialWindowSize(windows[0]);
            }
            SDL_free(static_cast<void*>(windows));
        }
    }
    if (g_state.dirty && --g_state.settle_frames <= 0) {
        FlushWindowState();
    }
}

void FlushWindowState() {
    if (!g_state.dirty || g_state.settings_file.empty()) {
        return;
    }
    if (SaveWindowSize(g_state.settings_file, static_cast<unsigned>(g_state.pending_w),
                       static_cast<unsigned>(g_state.pending_h))) {
        g_state.last_saved_w = g_state.pending_w;
        g_state.last_saved_h = g_state.pending_h;
        g_state.dirty = false;
    }
}

}  // namespace bof3
