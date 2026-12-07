#pragma once

#include <cstdint>
#include <filesystem>

namespace bof3 {
void InstallInputState(std::filesystem::path file);

std::uint16_t PollInputState();

}
