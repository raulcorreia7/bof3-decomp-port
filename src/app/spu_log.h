#pragma once

#include <filesystem>

namespace bof3 {

bool OpenSpuLog(const std::filesystem::path& file);

void AdvanceSpuLog();

void CloseSpuLog();

}
