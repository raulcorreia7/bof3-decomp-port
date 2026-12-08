#pragma once

#include <cstdint>

namespace psx
{

using AudioTapFn = void (*)(const std::int16_t* samples, int frames, void* userdata);

void SetAudioTap(AudioTapFn tap, void* userdata);
void SetAudioDigestTap(AudioTapFn tap, void* userdata);

void PumpAudioVBlank(unsigned ff_substeps = 1U);

void ArmAudioSmoothRamp();

void ShutdownAudio();

}
