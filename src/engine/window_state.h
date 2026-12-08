#pragma once

#include <filesystem>

namespace engine
{
void InstallWindowState(std::filesystem::path settings_file, unsigned saved_w, unsigned saved_h);

void PollWindowState();

void FlushWindowState();

}
