#pragma once

#include <filesystem>

namespace bof3 {

bool OpenAudioSink(const std::filesystem::path& wav);

void PumpAudioSink();

void CloseAudioSink();

}
