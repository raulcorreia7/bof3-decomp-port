#pragma once

#include <cstdint>
#include <span>

namespace bof3::utils {

[[nodiscard]] std::uint32_t Crc32Update(std::uint32_t seed,
                                        std::span<const std::uint8_t> data) noexcept;
[[nodiscard]] std::uint32_t Crc32(std::span<const std::uint8_t> data) noexcept;

}  // namespace bof3::utils
