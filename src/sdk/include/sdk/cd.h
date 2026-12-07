#pragma once

#include <cstdint>

namespace bof3 {
class DiscSource;

bool AttachDisc(DiscSource& source);

void RouteCodeBytes(std::uint32_t begin, std::uint32_t end);

void DeliverCdSectors();

}
