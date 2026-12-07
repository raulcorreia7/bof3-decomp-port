#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace bof3::utils {

[[nodiscard]] std::string_view TrimAscii(std::string_view text) noexcept;
[[nodiscard]] std::string LowerAscii(std::string_view text);
[[nodiscard]] std::string UpperAscii(std::string_view text);
[[nodiscard]] bool EqualsIgnoreCaseAscii(std::string_view a, std::string_view b) noexcept;
[[nodiscard]] bool StartsWithIgnoreCaseAscii(std::string_view text,
                                             std::string_view prefix) noexcept;
[[nodiscard]] std::vector<std::string_view> SplitTrimmed(std::string_view text, char delimiter,
                                                         bool skip_empty = true);
[[nodiscard]] std::string HexEncode(std::span<const std::uint8_t> bytes, bool uppercase = false);

}  // namespace bof3::utils
