#pragma once

#include <filesystem>

namespace bof3 {
void InstallInputState(std::filesystem::path file);

void PollInputState();

}
