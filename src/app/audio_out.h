#pragma once

#include <cstdint>
#include <filesystem>

namespace bof3
{

bool OpenAudioOut(const std::filesystem::path& wav);

void PumpAudioOut(std::uint64_t vsyncs);

void CloseAudioOut();

}
