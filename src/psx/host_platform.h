#pragma once

#include <cstdint>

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

using HostEventFn = void (*)(const SDL_Event* event, void* userdata);

void SetHostEventListener(HostEventPriority slot, HostEventFn fn, void* userdata) noexcept;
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

} // namespace psx
