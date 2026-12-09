#include "engine/ui_fonts.h"

#include <cstddef>
#include <span>
#include <string>
#include <string_view>

namespace engine
{
namespace font_data
{
[[nodiscard]] std::span<const std::string_view> InterRegularParts() noexcept;
[[nodiscard]] std::span<const std::string_view> InterSemiBoldParts() noexcept;
[[nodiscard]] std::span<const std::string_view> PromptIconsParts() noexcept;
}

namespace
{

std::string JoinParts(std::span<const std::string_view> parts)
{
    std::size_t total = 0U;
    for (const std::string_view part : parts)
    {
        total += part.size();
    }
    std::string out;
    out.reserve(total);
    for (const std::string_view part : parts)
    {
        out.append(part);
    }
    return out;
}

}

const char* FontInterRegularBase85()
{
    static const std::string s_joined = JoinParts(font_data::InterRegularParts());
    return s_joined.c_str();
}

const char* FontInterSemiBoldBase85()
{
    static const std::string s_joined = JoinParts(font_data::InterSemiBoldParts());
    return s_joined.c_str();
}

const char* FontPromptIconsBase85()
{
    static const std::string s_joined = JoinParts(font_data::PromptIconsParts());
    return s_joined.c_str();
}

}
