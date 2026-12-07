#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace bof3::disc {
std::string NormalizePath(std::string_view path);

std::uint32_t ReadLe32(const std::uint8_t* bytes);

}
