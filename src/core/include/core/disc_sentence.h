#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace bof3 {
std::optional<std::string> SerialInSystemCnf(std::string_view text);

std::string WrongDiscSentence(const std::optional<std::string>& found, std::string_view supported,
                              std::string_view region, std::string_view reason);

}
