#pragma once

#include <array>
#include <cstdint>
#include <span>

namespace bof3::disc {
inline constexpr std::size_t kSha1Size = 20;

std::array<std::uint8_t, kSha1Size> Sha1(std::span<const std::uint8_t> data);

}
