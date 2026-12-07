#include "core/disc_sentence.h"

#include <cctype>
#include <cstddef>
#include <format>
#include <optional>
#include <string>
#include <string_view>

namespace bof3 {
namespace {
constexpr std::string_view kSerialShape = "AAAA_000.00";

bool Matches(char shape, char c) {
    const auto byte = static_cast<unsigned char>(c);
    if (shape == 'A') {
        return std::isupper(byte) != 0;
    }
    if (shape == '0') {
        return std::isdigit(byte) != 0;
    }
    return c == shape;
}

bool Fits(std::string_view text, std::size_t at) {
    if (at + kSerialShape.size() > text.size()) {
        return false;
    }
    for (std::size_t i = 0; i < kSerialShape.size(); ++i) {
        const char c = text[at + i];
        const char shape = kSerialShape[i];
        if (!Matches(shape, c)) {
            return false;
        }
    }
    return true;
}

}

std::optional<std::string> SerialInSystemCnf(std::string_view text) {
    constexpr std::size_t kLetters = 4;
    constexpr std::size_t kTail = 9;
    for (std::size_t at = 0; at < text.size(); ++at) {
        if (Fits(text, at)) {
            return std::format("{}-{}{}", text.substr(at, kLetters), text.substr(at + kLetters + 1, 3),
                               text.substr(at + kTail, 2));
        }
    }
    return std::nullopt;
}

std::string WrongDiscSentence(const std::optional<std::string>& found, std::string_view supported,
                              std::string_view region, std::string_view reason) {
    if (!found) {
        return std::format("This is not a PlayStation disc. Drop your Breath of Fire III ({}, {}) "
                           "disc image or its extracted folder.",
                           region, supported);
    }
    if (*found != supported) {
        return std::format("This is {}, but this build plays Breath of Fire III ({}, {}). Drop "
                           "that disc instead.",
                           *found, region, supported);
    }
    return std::format("This disc is not the supported release ({}): {}. It may be damaged; make "
                       "the image again.",
                       supported, reason);
}

}
