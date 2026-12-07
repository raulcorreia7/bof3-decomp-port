#pragma once

#include <cstdint>
#include <string_view>

namespace bof3
{
class DiscSource;

struct LogoMovieSpec
{
    std::string_view path;
    std::uint32_t sectors = 0;
    bool is_pal = false;
};

bool PlayLogoMovie(DiscSource& disc, const LogoMovieSpec& spec);

}
