#pragma once

#include <cstdint>

namespace bof3
{

void ResetLz77Decoder() noexcept;

} // namespace bof3

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    void LZ77_DecodeBegin(std::uint8_t* dest);
    std::int32_t LZ77_DecodeStep(void);
}
// NOLINTEND(readability-identifier-naming)
