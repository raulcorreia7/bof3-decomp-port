#pragma once

#include "psx/backend.h"

#include <filesystem>

struct SDL_GPUDevice;
struct SDL_Window;
union SDL_Event;

namespace engine
{

class WindowController
{
public:
    WindowController() = default;
    ~WindowController();

    WindowController(const WindowController&) = delete;
    WindowController& operator=(const WindowController&) = delete;

    void Install(std::filesystem::path settings_file, unsigned saved_w, unsigned saved_h);
    void Poll();
    void Flush();

private:
    static void OnGpuInit(SDL_Window* window, SDL_GPUDevice* device);
    static void OnSdlEvent(const SDL_Event* event);
    static void OnDestroy();

    void ApplyInitialWindowSize(SDL_Window* window);
    void RecordResize(SDL_Window* window, int w, int h);

    std::filesystem::path m_settings_file;
    unsigned m_saved_w = 0;
    unsigned m_saved_h = 0;
    SDL_Window* m_window = nullptr;
    int m_last_saved_w = 0;
    int m_last_saved_h = 0;
    int m_pending_w = 0;
    int m_pending_h = 0;
    int m_settle_frames = 0;
    bool m_installed = false;
    bool m_initialized = false;
    bool m_dirty = false;
    psx::OverlayGpuInitFn m_prev_init_cb = nullptr;
    psx::OverlaySdlEventFn m_prev_event_cb = nullptr;
    psx::OverlayDestroyFn m_prev_destroy_cb = nullptr;
};

} // namespace engine
