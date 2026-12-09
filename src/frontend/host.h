#pragma once

#include <cstdint>
#include <filesystem>
#include <span>

struct SDL_Window;
union SDL_Event;

namespace psx
{

enum class HostEventPriority : std::uint8_t
{
    Window = 0,
    Input = 1,
    Overlay = 2,
    Count = 3,
};

class IEventListener
{
public:
    virtual ~IEventListener() = default;

    virtual void OnEvent(const SDL_Event& event) = 0;
};

void SetHostEventListener(HostEventPriority slot, IEventListener* listener) noexcept;
void RemoveHostEventListener(HostEventPriority slot, const IEventListener* listener) noexcept;
void PollHostEvents();

[[nodiscard]] bool InitHostVideo(bool headless);
void ShutdownHostPlatform();

[[nodiscard]] bool IsHeadlessMode() noexcept;
[[nodiscard]] SDL_Window* HostWindow() noexcept;
[[nodiscard]] bool IsHostWindowVisible() noexcept;
[[nodiscard]] bool IsHostInBackground() noexcept;
[[nodiscard]] bool ConsumeHostTimingReset() noexcept;
void ApplyPendingHostFullscreen();
void SetHostWindowSizeInPixels(int width, int height);

void SetWindowTitle(const char* title);
void SetHeadlessMode(bool headless);
void SetFullscreen(bool fullscreen);
[[nodiscard]] bool IsFullscreen();
[[nodiscard]] bool IsWindowFocused();
[[nodiscard]] bool QuitRequested();
void RequestQuit();
void ShutdownPlatform();

[[nodiscard]] bool SaveRgb24Png(const std::filesystem::path& path,
                                std::span<const std::uint8_t> rgb, int stride_w, int x, int y,
                                int w, int h);
[[nodiscard]] bool SaveRgba32Png(const std::filesystem::path& path,
                                 std::span<const std::uint8_t> rgba, int w, int h);

} // namespace psx
