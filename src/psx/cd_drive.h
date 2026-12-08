#pragma once

#include <cstdint>

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    struct CdlLOC
    {
        std::uint8_t minute, second, sector, track;
    };
}

// NOLINTEND(readability-identifier-naming)

namespace bof3
{
class DiscSource;

void AttachDiscDrive(DiscSource& source);
}
