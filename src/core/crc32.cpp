#include "core/crc32.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace core
{

namespace
{

constexpr std::uint32_t kCrc32Polynomial = 0xEDB88320U;
constexpr std::size_t kTableSize = 256;
constexpr unsigned kBitsPerByte = 8U;
constexpr std::uint32_t kByteMask = 0xFFU;

consteval std::array<std::uint32_t, kTableSize> MakeCrc32Table() noexcept
{
    std::array<std::uint32_t, kTableSize> table{};
    for (std::uint32_t i = 0; i < table.size(); ++i)
    {
        std::uint32_t value = i;
        for (unsigned bit = 0; bit < kBitsPerByte; ++bit)
        {
            value = (value & 1U) != 0U ? (value >> 1U) ^ kCrc32Polynomial : (value >> 1U);
        }
        table[i] = value;
    }
    return table;
}

constexpr std::array<std::uint32_t, kTableSize> kCrc32Table = MakeCrc32Table();

}

std::uint32_t Crc32Update(std::uint32_t seed, std::span<const std::uint8_t> data) noexcept
{
    std::uint32_t crc = ~seed;
    for (const std::uint8_t byte : data)
    {
        crc = kCrc32Table[(crc ^ byte) & kByteMask] ^ (crc >> kBitsPerByte);
    }
    return ~crc;
}

std::uint32_t Crc32(std::span<const std::uint8_t> data) noexcept
{
    return Crc32Update(0U, data);
}

}
