#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>

namespace psx
{

inline constexpr std::size_t kMemCardSize = 128U * 1024U;
inline constexpr std::size_t kMemCardFrameSize = 128U;
inline constexpr std::size_t kMemCardBlockSize = 8192U;
inline constexpr std::size_t kMemCardBlockCount = 16U;
inline constexpr std::size_t kMemCardSlotCount = 15U;
inline constexpr std::size_t kMemCardFrameCount = kMemCardSize / kMemCardFrameSize;

// Resolve the memory card save directory: BOF3_SAVE_DIR overrides everything;
// otherwise headless runs stay strictly in memory, and windowed runs use <settings_dir>/saves.
std::filesystem::path ResolveSaveDir(const std::filesystem::path& settings_dir, bool headless);

// Configure where card1.mcr and card2.mcr are persisted.
// An empty path keeps both cards strictly in memory.
void ConfigureMemCards(const std::filesystem::path& save_dir);

using MemCardWriteSinkFn = bool (*)(const std::filesystem::path& path,
                                    std::span<const std::uint8_t> data);

// Optional async persistence hook installed by the engine layer.
// Passing nullptr restores synchronous core::WriteFileAtomic persistence.
void SetMemCardWriteSink(MemCardWriteSinkFn sink);

// Reset both cards in memory, reloading from the configured save directory if set.
void ResetMemCards();

// Read-only view of a card's raw 128 KB image (port 0 = card1.mcr, port 1 = card2.mcr).
std::span<const std::uint8_t> MemCardData(int port);

// Compute the PS1 127-byte XOR checksum for a 128-byte memory card frame.
std::uint8_t MemCardFrameChecksum(std::span<const std::uint8_t, kMemCardFrameSize> frame);

} // namespace psx
