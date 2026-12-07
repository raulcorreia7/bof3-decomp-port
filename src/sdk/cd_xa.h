#pragma once

#include <cstdint>

namespace bof3::cd {
struct Volume {
    int left_to_left = 128;
    int left_to_right = 0;
    int right_to_right = 128;
    int right_to_left = 0;
};

void XaReset();

void XaPlay(const std::uint8_t* raw_sector);

void XaSetVolume(const Volume& volume);

void XaSetMute(bool mute);

}
