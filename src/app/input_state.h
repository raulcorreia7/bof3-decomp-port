#pragma once

#include "core/keybindings.h"

#include <cstdint>
#include <filesystem>

namespace bof3 {
void InstallInputState(std::filesystem::path file);

void CloseInputState();

void SetInputLayer(InputLayer layer);

RouterOutput PollInputRouter();

std::uint16_t PollInputState();

}
