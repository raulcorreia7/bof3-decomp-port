#pragma once

#include <cstdint>
#include <span>
#include <vector>

namespace bof3
{
class DiscSource;

bool AttachDisc(DiscSource& source);

DiscSource* AttachedDisc();

void RouteCodeBytes(std::uint32_t begin, std::uint32_t end);

void DeliverCdSectors();

void SetFastCdLoad(bool enabled);

[[nodiscard]] bool FastCdLoadEnabled();

[[nodiscard]] std::vector<std::uint8_t> CaptureCdSnapshot();

[[nodiscard]] bool RestoreCdSnapshot(std::span<const std::uint8_t> data);

}
