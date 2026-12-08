#include "window_state.h"

#include "psx/backend.h"
#include "psx/host_platform.h"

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

WindowController* s_active_window = nullptr;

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

} // namespace

WindowController::~WindowController()
{
    Flush();
    if (m_installed)
    {
        psx::SetHostEventListener(psx::HostEventPriority::Window, nullptr, nullptr);
    }
    if (s_active_window == this)
    {
        s_active_window = nullptr;
    }
}

void WindowController::ApplyInitialWindowSize(SDL_Window* window)
{
    if (window == nullptr || m_initialized)
    {
        return;
    }
    m_window = window;
    m_initialized = true;

    const bool has_saved = m_saved_w >= static_cast<unsigned>(kMinWindowWidth) &&
                           m_saved_h >= static_cast<unsigned>(kMinWindowHeight);
    const Size target =
        has_saved ? ClampToDisplay(window, static_cast<int>(m_saved_w), static_cast<int>(m_saved_h))
                  : ChooseDefaultSize(window);

    SDL_SetWindowSize(window, target.w, target.h);
    SDL_SetWindowPosition(window, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED);
    m_last_saved_w = target.w;
    m_last_saved_h = target.h;
    m_pending_w = target.w;
    m_pending_h = target.h;
    m_dirty = false;
}

void WindowController::RecordResize(SDL_Window* window, int w, int h)
{
    if (!m_initialized || window != m_window || !IsNormalWindow(window))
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
    if (w == m_last_saved_w && h == m_last_saved_h)
    {
        m_dirty = false;
        return;
    }
    m_pending_w = w;
    m_pending_h = h;
    m_settle_frames = kSettleFrames;
    m_dirty = true;
}

void WindowController::OnGpuInit(SDL_Window* window, SDL_GPUDevice* device)
{
    WindowController* self = s_active_window;
    if (self == nullptr)
    {
        return;
    }
    if (self->m_prev_init_cb != nullptr)
    {
        self->m_prev_init_cb(window, device);
    }
    self->ApplyInitialWindowSize(window);
}

void WindowController::OnSdlEvent(const SDL_Event* event, void* userdata)
{
    auto* self = static_cast<WindowController*>(userdata);
    if (self == nullptr || event == nullptr)
    {
        return;
    }
    if (event->type == SDL_EVENT_WINDOW_RESIZED)
    {
        SDL_Window* window = SDL_GetWindowFromID(event->window.windowID);
        self->RecordResize(window, event->window.data1, event->window.data2);
    }
    else if (event->type == SDL_EVENT_QUIT || event->type == SDL_EVENT_WINDOW_CLOSE_REQUESTED)
    {
        self->Flush();
    }
}

void WindowController::OnDestroy()
{
    WindowController* self = s_active_window;
    if (self == nullptr)
    {
        return;
    }
    self->Flush();
    if (self->m_prev_destroy_cb != nullptr)
    {
        self->m_prev_destroy_cb();
    }
}

void WindowController::Install(std::filesystem::path settings_file, unsigned saved_w,
                               unsigned saved_h)
{
    m_settings_file = std::move(settings_file);
    m_saved_w = saved_w;
    m_saved_h = saved_h;
    m_window = nullptr;
    m_last_saved_w = 0;
    m_last_saved_h = 0;
    m_pending_w = 0;
    m_pending_h = 0;
    m_settle_frames = 0;
    m_installed = true;
    m_initialized = false;
    m_dirty = false;
    s_active_window = this;
    m_prev_init_cb = psx::SetOverlayGpuInitCallback(&WindowController::OnGpuInit);
    psx::SetHostEventListener(psx::HostEventPriority::Window, &WindowController::OnSdlEvent, this);
    m_prev_destroy_cb = psx::SetOverlayDestroyCallback(&WindowController::OnDestroy);
}

void WindowController::Poll()
{
    if (!m_installed)
    {
        return;
    }
    if (!m_initialized)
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
    if (m_dirty && --m_settle_frames <= 0)
    {
        Flush();
    }
}

void WindowController::Flush()
{
    if (!m_dirty || m_settings_file.empty())
    {
        return;
    }
    if (SaveWindowSize(m_settings_file, static_cast<unsigned>(m_pending_w),
                       static_cast<unsigned>(m_pending_h)))
    {
        m_last_saved_w = m_pending_w;
        m_last_saved_h = m_pending_h;
        m_dirty = false;
    }
}

} // namespace engine
