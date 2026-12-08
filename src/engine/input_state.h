#pragma once

#include "engine/keybindings.h"

#include <cstdint>
#include <filesystem>

namespace engine
{
void InstallInputState(std::filesystem::path file);

void CloseInputState();

void SetInputLayer(InputLayer layer);

[[nodiscard]] Keybindings CurrentKeybindings();

void ApplyKeybindings(const Keybindings& bindings);

[[nodiscard]] PadDeviceState CurrentGamepadState();

[[nodiscard]] int ConnectedGamepadCount();

[[nodiscard]] float LastGamepadPollUs();

RouterOutput PollInputRouter();

}
