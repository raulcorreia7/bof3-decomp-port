#pragma once

#include <filesystem>

namespace bof3 {

bool OpenAudioOut(const std::filesystem::path& wav);

void PumpAudioOut();

void CloseAudioOut();

}
