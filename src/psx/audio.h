#pragma once

#include <cstdint>

namespace bof3
{

using AudioTapFn = void (*)(const std::int16_t* samples, int frames, void* userdata);

void SetAudioTap(AudioTapFn tap, void* userdata);

void PumpAudioVBlank();

void ArmAudioSmoothRamp();

}
