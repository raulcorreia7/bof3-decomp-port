#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

struct SDL_Window;
union SDL_Event;

namespace psx
{

inline constexpr std::size_t kPadBufferSize = 34;

enum class HostEventPriority : std::uint8_t
{
    Window = 0,
    Input = 1,
    Overlay = 2,
    Count = 3,
};

using HostEventFn = void (*)(const SDL_Event* event, void* userdata);
using OverlaySdlEventFn = void (*)(const SDL_Event* event);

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

void SetWindowTitle(const char* title);
void SetHeadlessMode(bool headless);
void SetFullscreen(bool fullscreen);
[[nodiscard]] bool IsFullscreen();
[[nodiscard]] bool IsWindowFocused();
[[nodiscard]] bool QuitRequested();
void RequestQuit();
void ShutdownPlatform();
[[nodiscard]] bool IsPalVideoMode();
void SetPadBuffer(int port, std::span<const char> buffer);
void SetVSyncHook(void (*callback)());
void SetVSyncChannelCallback(int channel, void (*callback)());
OverlaySdlEventFn SetOverlaySdlEventCallback(OverlaySdlEventFn callback);

}
