#pragma once

#include "machine/save_codec.h"

#include <cstdint>
#include <span>

namespace bof3
{

inline constexpr std::uint32_t kBof3PayloadOffset = 0x200U;
inline constexpr std::uint32_t kBof3PayloadLength = 0x10B0U;
inline constexpr std::uint32_t kBof3ChecksumOffset = 0x270U;

[[nodiscard]] std::uint16_t ComputeBof3SaveChecksum(std::span<const std::uint8_t> block);
[[nodiscard]] bool VerifyBof3SaveChecksum(std::span<const std::uint8_t> block);
void UpdateBof3SaveChecksum(std::span<std::uint8_t> block);

[[nodiscard]] const machine::ISaveSlotCodec& Bof3SaveSlotCodec() noexcept;

}
