// The game's CD access on the user's disc source (see cd.cpp).
#pragma once

#include <cstdint>

namespace bof3 {

class DiscSource;

// Puts `source` in the drive: CdSearchFile answers from it, and its sectors reach libcd
// (an image through PsyZ's own reader, which also streams XA audio; an extracted tree
// through PsyZ's read hook). False when PsyZ cannot use it; the reason is logged.
bool AttachDisc(DiscSource& source);

void RouteCodeBytes(std::uint32_t begin, std::uint32_t end);

// Calls the game's CdReadyCallback for each data sector due since the last call.
void DeliverCdSectors();

}  // namespace bof3
