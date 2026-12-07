// Applies a monitor-appropriate first-launch window size and remembers resizes in bof3.toml.
#pragma once

#include <filesystem>

namespace bof3 {

// Hooks PsyZ's SDL3 window lifecycle so the window opens at `saved_w x saved_h` (or a
// monitor-appropriate 4:3 default when zero) and persists later resizes into `settings_file`.
void InstallWindowState(std::filesystem::path settings_file, unsigned saved_w, unsigned saved_h);

// Applies window state if a non-SDL_GPU backend created the window, and flushes settled resizes.
void PollWindowState();

// Immediately saves any pending window resize to `settings_file`.
void FlushWindowState();

}  // namespace bof3
