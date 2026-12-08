#pragma once

#include <filesystem>

namespace engine
{

bool OpenSpuLog(const std::filesystem::path& file);

void AdvanceSpuLog();

void CloseSpuLog();

}
