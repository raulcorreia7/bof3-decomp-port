#pragma once

#include <filesystem>

namespace engine
{

bool OpenAudioOut(const std::filesystem::path& wav);

void CloseAudioOut();

}
