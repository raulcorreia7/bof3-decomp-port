// Keyboard bindings from bof3.toml [input.keys], reloaded when the file changes, plus gamepads.
#pragma once

#include <filesystem>

namespace bof3 {

// Loads the bindings in `file` (the defaults when it is missing) and starts per-frame pad updates.
void InstallInputState(std::filesystem::path file);

// Checks the settings file for edits and publishes port 0's PS1 controller frame to PsyZ.
void PollInputState();

}  // namespace bof3
