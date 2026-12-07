#pragma once

#include <cstdint>
#include <string_view>

namespace bof3 {
class DiscSource;

struct LogoMovieSpec {
    std::string_view path;
    std::uint32_t sectors;
    bool is_pal;
};

bool PlayLogoMovie(DiscSource& disc, const LogoMovieSpec& spec);

}
