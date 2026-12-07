#include "utils/crc32.h"

#include <array>
#include <cstdint>
#include <span>

namespace bof3::utils {

namespace {

constexpr std::uint32_t kCrc32Polynomial = 0xEDB88320U;

consteval std::array<std::uint32_t, 256> MakeCrc32Table() noexcept {
    std::array<std::uint32_t, 256> table{};
    for (std::uint32_t i = 0; i < table.size(); ++i) {
        std::uint32_t value = i;
        for (int bit = 0; bit < 8; ++bit) {
            value = (value & 1U) != 0U ? (value >> 1U) ^ kCrc32Polynomial : (value >> 1U);
        }
        table[i] = value;
    }
    return table;
}

constexpr std::array<std::uint32_t, 256> kCrc32Table = MakeCrc32Table();

}  // namespace

std::uint32_t Crc32Update(std::uint32_t seed, std::span<const std::uint8_t> data) noexcept {
    std::uint32_t crc = ~seed;
    for (const std::uint8_t byte : data) {
        crc = kCrc32Table[(crc ^ byte) & 0xFFU] ^ (crc >> 8U);
    }
    return ~crc;
}

std::uint32_t Crc32(std::span<const std::uint8_t> data) noexcept {
    return Crc32Update(0U, data);
}

}  // namespace bof3::utils
