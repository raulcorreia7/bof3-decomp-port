#include "core/strings.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace core
{

namespace
{

constexpr bool IsAsciiSpace(char ch) noexcept
{
    return ch == ' ' || (ch >= '\t' && ch <= '\r');
}

constexpr char ToLowerAsciiChar(char ch) noexcept
{
    if (ch >= 'A' && ch <= 'Z')
    {
        return static_cast<char>(ch + ('a' - 'A'));
    }
    return ch;
}

constexpr char ToUpperAsciiChar(char ch) noexcept
{
    if (ch >= 'a' && ch <= 'z')
    {
        return static_cast<char>(ch - ('a' - 'A'));
    }
    return ch;
}

} // namespace

std::string_view TrimAscii(std::string_view text) noexcept
{
    while (!text.empty() && IsAsciiSpace(text.front()))
    {
        text.remove_prefix(1);
    }
    while (!text.empty() && IsAsciiSpace(text.back()))
    {
        text.remove_suffix(1);
    }
    return text;
}

std::string LowerAscii(std::string_view text)
{
    std::string out(text);
    for (char& ch : out)
    {
        ch = ToLowerAsciiChar(ch);
    }
    return out;
}

std::string UpperAscii(std::string_view text)
{
    std::string out(text);
    for (char& ch : out)
    {
        ch = ToUpperAsciiChar(ch);
    }
    return out;
}

bool EqualsIgnoreCaseAscii(std::string_view a, std::string_view b) noexcept
{
    if (a.size() != b.size())
    {
        return false;
    }
    for (std::size_t i = 0; i < a.size(); ++i)
    {
        if (ToLowerAsciiChar(a[i]) != ToLowerAsciiChar(b[i]))
        {
            return false;
        }
    }
    return true;
}

bool StartsWithIgnoreCaseAscii(std::string_view text, std::string_view prefix) noexcept
{
    if (text.size() < prefix.size())
    {
        return false;
    }
    return EqualsIgnoreCaseAscii(text.substr(0, prefix.size()), prefix);
}

std::vector<std::string_view> SplitTrimmed(std::string_view text, char delimiter, bool skip_empty)
{
    std::vector<std::string_view> parts;
    if (TrimAscii(text).empty())
    {
        return parts;
    }
    while (true)
    {
        const std::size_t pos = text.find(delimiter);
        const std::string_view part = TrimAscii(text.substr(0, pos));
        if (!part.empty() || !skip_empty)
        {
            parts.push_back(part);
        }
        if (pos == std::string_view::npos)
        {
            break;
        }
        text.remove_prefix(pos + 1);
    }
    return parts;
}

std::string HexEncode(std::span<const std::uint8_t> bytes, bool uppercase)
{
    constexpr std::string_view kLower = "0123456789abcdef";
    constexpr std::string_view kUpper = "0123456789ABCDEF";
    constexpr unsigned kHighNibbleShift = 4U;
    constexpr std::uint8_t kLowNibbleMask = 0x0FU;
    const std::string_view digits = uppercase ? kUpper : kLower;

    std::string out;
    out.reserve(bytes.size() * 2);
    for (const std::uint8_t byte : bytes)
    {
        out.push_back(digits[byte >> kHighNibbleShift]);
        out.push_back(digits[byte & kLowNibbleMask]);
    }
    return out;
}

}
