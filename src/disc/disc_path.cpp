#include "disc_path.h"

#include <cctype>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace bof3::disc {
std::string NormalizePath(std::string_view path) {
    if (const std::size_t version = path.find(';'); version != std::string_view::npos) {
        path = path.substr(0, version);
    }

    std::string out;
    out.reserve(path.size());
    for (const char c : path) {
        const auto byte = static_cast<unsigned char>(c);
        out += c == '\\' ? '/' : static_cast<char>(std::toupper(byte));
    }

    out.erase(0, out.find_first_not_of('/'));
    return out;
}

std::uint32_t ReadLe32(const std::uint8_t* bytes) {
    std::uint32_t value = 0;
    for (std::size_t i = 0; i < sizeof(value); ++i) {
        value |= static_cast<std::uint32_t>(bytes[i]) << (8 * i);
    }
    return value;
}

}
