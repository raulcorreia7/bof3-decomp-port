#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

namespace engine
{

struct CompressedFontData
{
    std::span<const std::uint32_t> words;
    std::size_t compressed_size = 0;
};

[[nodiscard]] CompressedFontData FontInterRegular();
[[nodiscard]] CompressedFontData FontInterSemiBold();
[[nodiscard]] CompressedFontData FontPromptIcons();

namespace glyphs
{
inline constexpr std::uint16_t kPromptRangeStart = 0x2190U;
inline constexpr std::uint16_t kPromptRangeEnd = 0x24FFU;

// PromptFont (CC0-1.0) UTF-8 icon strings (PlayStation / generic gamepad)
inline constexpr const char* kPsCross = "\xE2\x87\xA3"; // U+21E3 PF_SONY_A
inline constexpr const char* kPsCircle = "\xE2\x87\xA2"; // U+21E2 PF_SONY_B
inline constexpr const char* kPsSquare = "\xE2\x87\xA0"; // U+21E0 PF_SONY_X
inline constexpr const char* kPsTriangle = "\xE2\x87\xA1"; // U+21E1 PF_SONY_Y
inline constexpr const char* kPsL1 = "\xE2\x86\xB0"; // U+21B0 PF_SONY_LEFT_SHOULDER
inline constexpr const char* kPsR1 = "\xE2\x86\xB1"; // U+21B1 PF_SONY_RIGHT_SHOULDER
inline constexpr const char* kPsL2 = "\xE2\x86\xB2"; // U+21B2 PF_SONY_LEFT_TRIGGER
inline constexpr const char* kPsR2 = "\xE2\x86\xB3"; // U+21B3 PF_SONY_RIGHT_TRIGGER
inline constexpr const char* kPsL3 = "\xE2\x86\xBA"; // U+21BA PF_ANALOG_L_CLICK
inline constexpr const char* kPsR3 = "\xE2\x86\xBB"; // U+21BB PF_ANALOG_R_CLICK
inline constexpr const char* kDpadUp = "\xE2\x86\x9F"; // U+219F PF_DPAD_UP
inline constexpr const char* kDpadDown = "\xE2\x86\xA1"; // U+21A1 PF_DPAD_DOWN
inline constexpr const char* kDpadLeft = "\xE2\x86\x9E"; // U+219E PF_DPAD_LEFT
inline constexpr const char* kDpadRight = "\xE2\x86\xA0"; // U+21A0 PF_DPAD_RIGHT
inline constexpr const char* kDpad = "\xE2\x87\x8E"; // U+21CE PF_DPAD
inline constexpr const char* kStickLeft = "\xE2\x87\x8B"; // U+21CB PF_ANALOG_L
inline constexpr const char* kStickRight = "\xE2\x87\x8C"; // U+21CC PF_ANALOG_R
inline constexpr const char* kStickLUp = "\xE2\x86\xBE"; // U+21BE PF_ANALOG_L_UP
inline constexpr const char* kStickLDown = "\xE2\x87\x82"; // U+21C2 PF_ANALOG_L_DOWN
inline constexpr const char* kStickLLeft = "\xE2\x86\xBC"; // U+21BC PF_ANALOG_L_LEFT
inline constexpr const char* kStickLRight = "\xE2\x87\x80"; // U+21C0 PF_ANALOG_L_RIGHT
inline constexpr const char* kStickRUp = "\xE2\x86\xBF"; // U+21BF PF_ANALOG_R_UP
inline constexpr const char* kStickRDown = "\xE2\x87\x83"; // U+21C3 PF_ANALOG_R_DOWN
inline constexpr const char* kStickRLeft = "\xE2\x86\xBD"; // U+21BD PF_ANALOG_R_LEFT
inline constexpr const char* kStickRRight = "\xE2\x87\x81"; // U+21C1 PF_ANALOG_R_RIGHT
inline constexpr const char* kStart = "\xE2\x87\xB8"; // U+21F8 PF_GAMEPAD_START
inline constexpr const char* kSelect = "\xE2\x87\xB7"; // U+21F7 PF_GAMEPAD_SELECT
inline constexpr const char* kGuide = "\xE2\x87\xB9"; // U+21F9 PF_GAMEPAD_HOME
}

}
