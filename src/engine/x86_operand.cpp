#include "x86_operand.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>

namespace engine
{
namespace
{
constexpr int kMaxPrefixes = 4;
constexpr std::size_t kPrefixCount = 11;
constexpr std::array<std::uint8_t, kPrefixCount> kPrefixes = {0x66, 0x67, 0xF0, 0xF2, 0xF3, 0x2E,
                                                              0x36, 0x3E, 0x26, 0x64, 0x65};
constexpr int kEsi = 6;
constexpr int kEdi = 7;
constexpr std::uint8_t kTwoByteEscape = 0x0F;
constexpr std::uint8_t kThreeByteEscape38 = 0x38;
constexpr std::uint8_t kThreeByteEscape3A = 0x3A;
constexpr std::uint8_t kMovMoffsFirst = 0xA0;
constexpr std::uint8_t kMovMoffsLast = 0xA3;
constexpr std::uint8_t kMovsByte = 0xA4;
constexpr std::uint8_t kMovsWord = 0xA5;
constexpr std::uint8_t kCmpsByte = 0xA6;
constexpr std::uint8_t kCmpsWord = 0xA7;
constexpr std::uint8_t kStosByte = 0xAA;
constexpr std::uint8_t kLodsByte = 0xAC;
constexpr std::uint8_t kLodsWord = 0xAD;
constexpr std::uint8_t kScasWord = 0xAF;
constexpr unsigned kModShift = 6U;
constexpr int kRmMask = 7;
constexpr int kModRegister = 3;
constexpr int kRmSib = 4;
constexpr int kRmDisplacementOnly = 5;

bool IsPrefix(std::uint8_t byte)
{
    return std::ranges::find(kPrefixes, byte) != kPrefixes.end();
}

bool ImpliedBase(std::uint8_t opcode, int& base)
{
    if (opcode >= kMovMoffsFirst && opcode <= kMovMoffsLast)
    {
        base = kNoBaseRegister;
        return true;
    }
    if (opcode == kMovsByte || opcode == kMovsWord || opcode == kLodsByte || opcode == kLodsWord)
    {
        base = kEsi;
        return true;
    }
    if ((opcode >= kCmpsByte && opcode <= kCmpsWord) ||
        (opcode >= kStosByte && opcode <= kScasWord))
    {
        base = kEdi;
        return true;
    }
    return false;
}

int ModRmBase(const std::uint8_t* modrm_byte)
{
    const int mod = *modrm_byte >> kModShift;
    const int rm = *modrm_byte & kRmMask;
    if (mod == kModRegister)
    {
        return kNoBaseRegister;
    }
    if (rm == kRmSib)
    {
        const int base = modrm_byte[1] & kRmMask;
        return base == kRmDisplacementOnly && mod == 0 ? kNoBaseRegister : base;
    }
    return rm == kRmDisplacementOnly && mod == 0 ? kNoBaseRegister : rm;
}

}

int BaseRegister(const std::uint8_t* instruction)
{
    const std::uint8_t* ip = instruction;
    for (int n = 0; n < kMaxPrefixes && IsPrefix(*ip); ++n)
    {
        ++ip;
    }

    const std::uint8_t opcode = *ip++;
    int base = kNoBaseRegister;
    if (ImpliedBase(opcode, base))
    {
        return base;
    }

    if (opcode == kTwoByteEscape)
    {
        const std::uint8_t second = *ip++;
        if (second == kThreeByteEscape38 || second == kThreeByteEscape3A)
        {
            ++ip;
        }
    }
    return ModRmBase(ip);
}

}
