#pragma once

#include <cstddef>
#include <cstdint>

namespace bof3
{

inline constexpr int kXaUnityVolume = 128;

struct XaVolume
{
    int left_to_left = kXaUnityVolume;
    int left_to_right = 0;
    int right_to_right = kXaUnityVolume;
    int right_to_left = 0;
};

void XaReset();
void XaPlay(const std::uint8_t* raw_sector);
void XaSetVolume(const XaVolume& volume);
void XaSetMute(bool mute);
std::size_t XaPullSamples(std::int16_t* out, std::size_t num_frames);

}
