#pragma once

#include "app/keybindings.h"

#include <cstdint>
#include <filesystem>

namespace bof3
{
void InstallInputState(std::filesystem::path file);

void CloseInputState();

void SetInputLayer(InputLayer layer);

[[nodiscard]] Keybindings CurrentKeybindings();

void ApplyKeybindings(const Keybindings& bindings);

[[nodiscard]] PadDeviceState CurrentGamepadState();

[[nodiscard]] int ConnectedGamepadCount();

RouterOutput PollInputRouter();

}
