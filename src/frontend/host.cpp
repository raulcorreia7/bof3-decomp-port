#include "frontend/host.h"

#include "psx/backend.h"
#include "psx/video.h"
#include "psx/vsync.h"

#include "core/clock.h"
#include "core/fs.h"
#include "core/log.h"
#include "core/math.h"
#include "core/raii.h"
#include "frontend/video_sdl3.h"
#include "platform/platform.h"
#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <format>
#include <ratio>
#include <span>
#include <string>
#include <string_view>
#include <system_error>

namespace frontend::gpu_detail
{
bool InitGpuDevice(SDL_Window* window, bool headless);
void ShutdownGpuDevice();
void ResetGpuState();
void GpuNotifyWindowResized(int width, int height);
void GpuNotifyDisplayChanged();
void GpuPrepareForSurfaceChange();
}

namespace frontend
{
namespace
{
constexpr int kDefaultWindowWidth = 1280;
constexpr int kDefaultWindowHeight = 960;
constexpr std::size_t kTitleCapacity = 256U;
constexpr float kRoundHalf = 0.5F;

template <auto DestroyFn> struct SdlDeleter
{
    template <typename T> void operator()(T* ptr) const noexcept
    {
        if (ptr != nullptr)
        {
            DestroyFn(ptr);
        }
    }
};

using UniqueWindow = core::UniqueHandle<SDL_Window, SdlDeleter<SDL_DestroyWindow>>;
using UniqueSurface = core::UniqueHandle<SDL_Surface, SdlDeleter<SDL_DestroySurface>>;

constexpr int kRgbBpp = 3;
constexpr int kRgbaBpp = 4;

bool SavePngSurface(const std::filesystem::path& path, SDL_PixelFormat format,
                    std::span<const std::uint8_t> pixels, int stride_bytes, int x, int y, int w,
                    int h, int bpp)
{
    if (w <= 0 || h <= 0 || x < 0 || y < 0 || stride_bytes < (x + w) * bpp)
    {
        return false;
    }
    const std::size_t required =
        (static_cast<std::size_t>(y + h - 1) * static_cast<std::size_t>(stride_bytes)) +
        (static_cast<std::size_t>(x + w) * static_cast<std::size_t>(bpp));
    if (pixels.size() < required)
    {
        return false;
    }
    const UniqueSurface surf(SDL_CreateSurface(w, h, format));
    if (!surf)
    {
        return false;
    }
    const std::size_t row_bytes = static_cast<std::size_t>(w) * static_cast<std::size_t>(bpp);
    auto* dst = static_cast<std::uint8_t*>(surf->pixels);
    for (int row = 0; row < h; ++row)
    {
        const std::size_t src_off =
            (static_cast<std::size_t>(y + row) * static_cast<std::size_t>(stride_bytes)) +
            (static_cast<std::size_t>(x) * static_cast<std::size_t>(bpp));
        std::memcpy(dst + (static_cast<std::size_t>(row) * static_cast<std::size_t>(surf->pitch)),
                    pixels.data() + src_off, row_bytes);
    }
    return SDL_SavePNG(surf.get(), path.string().c_str());
}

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
    std::string last_init_error;
    std::array<char, kTitleCapacity> title{"PSY-Z"};

    SDL_AtomicInt quit_requested{0};
    SDL_AtomicInt in_background{0};
    SDL_AtomicInt timing_reset{0};

    std::array<IEventListener*, static_cast<std::size_t>(HostEventPriority::Count)> listeners{};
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
    }
    else if (event->type == SDL_EVENT_WILL_ENTER_BACKGROUND ||
             event->type == SDL_EVENT_DID_ENTER_BACKGROUND)
    {
        SDL_SetAtomicInt(&s_host.in_background, 1);
    }
    else if (event->type == SDL_EVENT_DID_ENTER_FOREGROUND)
    {
        SDL_SetAtomicInt(&s_host.in_background, 0);
        SDL_SetAtomicInt(&s_host.timing_reset, static_cast<int>(TimingResetConsumer::Pacer) |
                                                   static_cast<int>(TimingResetConsumer::Gpu));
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

void SetHostEventListener(HostEventPriority slot, IEventListener* listener) noexcept
{
    const auto idx = static_cast<std::size_t>(slot);
    if (idx < s_host.listeners.size())
    {
        s_host.listeners[idx] = listener;
    }
}

void RemoveHostEventListener(HostEventPriority slot, const IEventListener* listener) noexcept
{
    const auto idx = static_cast<std::size_t>(slot);
    if (idx < s_host.listeners.size() && s_host.listeners[idx] == listener)
    {
        s_host.listeners[idx] = nullptr;
    }
}

void PollHostEvents()
{
    SDL_Event event{};
    while (SDL_PollEvent(&event))
    {
        HandleSystemEvent(event);
        for (IEventListener* listener : s_host.listeners)
        {
            if (listener != nullptr)
            {
                listener->OnEvent(event);
            }
        }
    }
}

bool IsWindowlessVideoDriver() noexcept
{
    const char* driver = core::GetEnv(SDL_HINT_VIDEO_DRIVER);
    return driver != nullptr &&
           (std::string_view(driver) == "offscreen" || std::string_view(driver) == "dummy");
}

bool InitHostVideo(bool headless)
{
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "0");
    if (!SDL_Init(SDL_INIT_VIDEO))
    {
        const char* err = SDL_GetError();
        core::Log::Error("psyz", "SDL_Init: {}", err);
        s_host.last_init_error = std::format("Video subsystem failed to start ({}).", err);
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
        const char* err = SDL_GetError();
        core::Log::Error("psyz", "SDL_CreateWindow: {}", err);
        s_host.last_init_error = std::format("Could not create game window ({}).", err);
        return false;
    }
    SDL_SyncWindow(s_host.window.get());
    SDL_GetWindowSizeInPixels(s_host.window.get(), &s_host.win_w, &s_host.win_h);
    s_host.window_visible = true;
    return true;
}

bool InitHostPlatform()
{
    if (psx::ActiveVideo() == nullptr)
    {
        psx::SetActiveVideo(&DefaultVideo());
    }
    if (s_host.initialized)
    {
        return s_host.init_ok;
    }
    s_host.initialized = true;
    if (!InitHostVideo(s_host.headless_mode))
    {
        return false;
    }
    if (!gpu_detail::InitGpuDevice(s_host.window.get(), s_host.headless_mode))
    {
        return false;
    }
    s_host.event_watch_installed = SDL_AddEventWatch(OnAppEvent, nullptr);
    s_host.init_ok = true;
    if (s_host.window)
    {
        SDL_GetWindowSizeInPixels(s_host.window.get(), &s_host.win_w, &s_host.win_h);
        gpu_detail::GpuNotifyWindowResized(s_host.win_w, s_host.win_h);
    }
    if (s_host.pending_fullscreen || s_host.fullscreen)
    {
        s_host.fullscreen_dirty = false;
        ApplyFullscreenState(true);
    }
    return true;
}

std::string_view LastHostInitError() noexcept
{
    return s_host.last_init_error;
}

void ShowHostErrorDialog(std::string_view title, std::string_view message)
{
    core::Log::Error("platform", "{}: {}", title, message);
    if (s_host.headless_mode || IsWindowlessVideoDriver())
    {
        return;
    }
    const std::string title_str(title);
    const std::string msg_str(message);
    (void)SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, title_str.c_str(), msg_str.c_str(),
                                   s_host.window.get());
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
    SDL_Quit();
    s_host.initialized = false;
    s_host.init_ok = false;
    s_host.last_init_error.clear();
}

namespace gpu_detail
{
void SetHostInitError(std::string_view message)
{
    s_host.last_init_error = std::string(message);
}
} // namespace gpu_detail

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

bool ConsumeHostTimingReset(TimingResetConsumer consumer) noexcept
{
    const int bit = static_cast<int>(consumer);
    int cur = SDL_GetAtomicInt(&s_host.timing_reset);
    while ((cur & bit) != 0)
    {
        if (SDL_CompareAndSwapAtomicInt(&s_host.timing_reset, cur, cur & ~bit))
        {
            return true;
        }
        cur = SDL_GetAtomicInt(&s_host.timing_reset);
    }
    return false;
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

void ToggleFullscreen()
{
    SetFullscreen(!IsFullscreen());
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

bool SaveRgb24Png(const std::filesystem::path& path, std::span<const std::uint8_t> rgb,
                  int stride_w, int x, int y, int w, int h)
{
    return SavePngSurface(path, SDL_PIXELFORMAT_RGB24, rgb, stride_w * kRgbBpp, x, y, w, h,
                          kRgbBpp);
}

bool SaveRgba32Png(const std::filesystem::path& path, std::span<const std::uint8_t> rgba, int w,
                   int h)
{
    return SavePngSurface(path, SDL_PIXELFORMAT_RGBA32, rgba, w * kRgbaBpp, 0, 0, w, h, kRgbaBpp);
}

std::filesystem::path ExecutableDir()
{
    const char* base = SDL_GetBasePath();
    return base != nullptr ? std::filesystem::path(base) : std::filesystem::path{};
}

std::filesystem::path ResolveConfigDir(std::string_view config_name, std::string_view extra_marker)
{
    std::error_code ec;
    std::filesystem::path exe_dir = ExecutableDir();
    if (!exe_dir.empty() &&
        (std::filesystem::exists(exe_dir / "portable.txt", ec) ||
         std::filesystem::exists(exe_dir / std::format("{}.toml", config_name), ec) ||
         (!extra_marker.empty() && std::filesystem::exists(exe_dir / extra_marker, ec))))
    {
        return exe_dir;
    }
    const std::string pref_app = std::format("{}-port", config_name);
    const core::UniqueHandle<char, SdlDeleter<SDL_free>> pref(
        SDL_GetPrefPath("", pref_app.c_str()));
    return pref ? std::filesystem::path(pref.get()) : std::filesystem::path{};
}

bool SaveCapturedFramePng(const std::filesystem::path& path, bool composite)
{
    int w = 0;
    int h = 0;
    const core::UniqueMalloc<unsigned char> rgb(composite ? AllocCapturedCompositeFrame(w, h)
                                                          : AllocCapturedFrame(w, h));
    if (!rgb || w <= 0 || h <= 0 || !core::EnsureParentDir(path))
    {
        return false;
    }
    return SaveRgb24Png(path,
                        {rgb.get(), static_cast<std::size_t>(w) * static_cast<std::size_t>(h) *
                                        static_cast<std::size_t>(kRgbBpp)},
                        w, 0, 0, w, h);
}

bool SaveVramPpm(const std::filesystem::path& path, int* width_out, int* height_out)
{
    int w = 0;
    int h = 0;
    const core::UniqueMalloc<unsigned char> rgb(AllocVramDump(w, h));
    if (width_out != nullptr)
    {
        *width_out = w;
    }
    if (height_out != nullptr)
    {
        *height_out = h;
    }
    if (!rgb || w <= 0 || h <= 0 || !core::EnsureParentDir(path))
    {
        return false;
    }
    const core::UniqueFile out = core::OpenFile(path, "wb");
    if (!out)
    {
        return false;
    }
    std::fprintf(out.get(), "P6\n%d %d\n255\n", w, h);
    std::fwrite(rgb.get(), static_cast<std::size_t>(kRgbBpp),
                static_cast<std::size_t>(w) * static_cast<std::size_t>(h), out.get());
    return true;
}

namespace
{
constexpr std::int64_t kSpinSliceNs = 200'000;
constexpr int kBackgroundWaitMs = 50;

void SleepPacedNs(std::int64_t sleep_ns) noexcept
{
    if (sleep_ns <= 0)
    {
        return;
    }
    const std::int64_t spin_ns = IsWindowFocused() ? kSpinSliceNs : 0;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::nanoseconds(sleep_ns);
    if (sleep_ns > spin_ns)
    {
        SDL_DelayNS(static_cast<Uint64>(sleep_ns - spin_ns));
    }
    if (spin_ns > 0)
    {
        while (std::chrono::steady_clock::now() < deadline)
        {
            SDL_CPUPauseInstruction();
        }
    }
}
}

PacedLoop::PacedLoop(bool is_pal) noexcept
    : m_clock(is_pal ? core::VideoStandard::Pal : core::VideoStandard::Ntsc),
      m_prev_clock_tp(std::chrono::steady_clock::now()), m_prev_frame_tp(m_prev_clock_tp)
{
}

void PacedLoop::ResetClock() noexcept
{
    m_clock.Reset();
    m_prev_clock_tp = m_prev_frame_tp = std::chrono::steady_clock::now();
}

PacedPlan PacedLoop::BeginTick(unsigned speed, bool uncapped)
{
    PacedPlan out{};
    if (IsHostInBackground())
    {
        (void)SDL_WaitEventTimeout(nullptr, kBackgroundWaitMs);
        ResetClock();
        out.slept = true;
        return out;
    }
    if (ConsumeHostTimingReset(TimingResetConsumer::Pacer))
    {
        ResetClock();
    }
    m_clock.SetVideoStandard(psx::IsPalVideoMode() ? core::VideoStandard::Pal
                                                   : core::VideoStandard::Ntsc);
    out.sim_start = std::chrono::steady_clock::now();
    const std::int64_t dt_ns =
        m_first_frame
            ? m_clock.VBlankDurationNs()
            : std::chrono::duration_cast<std::chrono::nanoseconds>(out.sim_start - m_prev_clock_tp)
                  .count();
    m_prev_clock_tp = out.sim_start;
    m_first_frame = false;

    const unsigned mult = std::max(1U, speed);
    if (uncapped)
    {
        m_clock.Reset();
        out.vblanks = mult;
        return out;
    }
    m_clock.SetSpeedRatio(1, 1);
    out.clock_plan = m_clock.Advance(dt_ns);
    out.vblanks = std::min(out.clock_plan.vblanks * mult, kMaxBatchVBlanks);
    if (out.vblanks == 0U && !GetVideoStats().driver_vsync &&
        out.clock_plan.time_to_next_tick_ns > 0)
    {
        SleepPacedNs(core::Clamp<std::int64_t>(out.clock_plan.time_to_next_tick_ns, 0,
                                               m_clock.VBlankDurationNs()));
        out.slept = true;
    }
    return out;
}

PacedTickTiming PacedLoop::EndTick(CSDL3Video& video, const PacedPlan& plan, bool uncapped,
                                   bool flush)
{
    const auto present_start = std::chrono::steady_clock::now();
    video.Present(flush);
    const auto present_end = std::chrono::steady_clock::now();
    if (!uncapped && !GetVideoStats().driver_vsync)
    {
        const auto spent_ns =
            std::chrono::duration_cast<std::chrono::nanoseconds>(present_end - plan.sim_start)
                .count();
        const auto sleep_ns = core::Clamp<std::int64_t>(
            plan.clock_plan.time_to_next_tick_ns - spent_ns, 0, m_clock.VBlankDurationNs());
        if (sleep_ns > 0)
        {
            SleepPacedNs(sleep_ns);
        }
    }
    const auto after_tp = std::chrono::steady_clock::now();
    const auto ms = [](auto a, auto b)
    { return static_cast<float>(std::chrono::duration<double, std::milli>(b - a).count()); };
    const float input_step_ms = plan.input_polled && plan.vblanks > 0U
                                    ? std::max(0.0F, ms(plan.input_done, plan.sim_start))
                                    : 0.0F;
    const PacedTickTiming timing{
        .total_ms = ms(m_prev_frame_tp, after_tp),
        .sim_ms = ms(plan.sim_start, present_start),
        .input_step_ms = input_step_ms,
        .present_wall_ms = ms(present_start, present_end),
        .pace_ms = ms(present_end, after_tp),
        .vblanks = plan.vblanks,
    };
    m_prev_frame_tp = after_tp;
    return timing;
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

} // namespace frontend

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    bool InitPlatform(void)
    {
        return frontend::InitHostPlatform();
    }

    void ResetPlatform(void)
    {
        frontend::gpu_detail::ResetGpuState();
        frontend::ShutdownHostPlatform();
    }

    void PsxBackend_SetTitle(const char* str)
    {
        frontend::SetWindowTitle(str);
    }
}
// NOLINTEND(readability-identifier-naming)
