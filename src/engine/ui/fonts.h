#pragma once

#include <cstdint>

namespace engine
{

[[nodiscard]] const char* FontInterRegularBase85();
[[nodiscard]] const char* FontInterSemiBoldBase85();
[[nodiscard]] const char* FontPromptIconsBase85();

namespace glyphs
{
inline constexpr std::uint16_t kPromptRangeStart = 0x2190U;
inline constexpr std::uint16_t kPromptRangeEnd = 0x24FFU;

inline constexpr const char* kPsCross = "\xE2\x87\xA3";
inline constexpr const char* kPsCircle = "\xE2\x87\xA2";
inline constexpr const char* kPsSquare = "\xE2\x87\xA0";
inline constexpr const char* kPsTriangle = "\xE2\x87\xA1";
inline constexpr const char* kPsL1 = "\xE2\x86\xB0";
inline constexpr const char* kPsR1 = "\xE2\x86\xB1";
inline constexpr const char* kPsL2 = "\xE2\x86\xB2";
inline constexpr const char* kPsR2 = "\xE2\x86\xB3";
inline constexpr const char* kPsL3 = "\xE2\x86\xBA";
inline constexpr const char* kPsR3 = "\xE2\x86\xBB";
inline constexpr const char* kDpadUp = "\xE2\x86\x9F";
inline constexpr const char* kDpadDown = "\xE2\x86\xA1";
inline constexpr const char* kDpadLeft = "\xE2\x86\x9E";
inline constexpr const char* kDpadRight = "\xE2\x86\xA0";
inline constexpr const char* kDpad = "\xE2\x87\x8E";
inline constexpr const char* kStickLeft = "\xE2\x87\x8B";
inline constexpr const char* kStickRight = "\xE2\x87\x8C";
inline constexpr const char* kStickLUp = "\xE2\x86\xBE";
inline constexpr const char* kStickLDown = "\xE2\x86\x82";
inline constexpr const char* kStickLLeft = "\xE2\x86\xBC";
inline constexpr const char* kStickLRight = "\xE2\x86\x80";
inline constexpr const char* kStickRUp = "\xE2\x86\xBF";
inline constexpr const char* kStickRDown = "\xE2\x86\x83";
inline constexpr const char* kStickRLeft = "\xE2\x86\xBD";
inline constexpr const char* kStickRRight = "\xE2\x86\x81";
inline constexpr const char* kStart = "\xE2\x87\xB8";
inline constexpr const char* kSelect = "\xE2\x87\xB7";
inline constexpr const char* kGuide = "\xE2\x87\xB9";
}

}
