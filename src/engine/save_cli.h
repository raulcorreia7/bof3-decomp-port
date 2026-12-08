#pragma once

#include "engine/options.h"

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>

namespace engine
{

inline constexpr std::uint32_t kBof3PayloadOffset = 0x200U;
inline constexpr std::uint32_t kBof3PayloadLength = 0x10B0U;
inline constexpr std::uint32_t kBof3ChecksumOffset = 0x270U;

enum class SaveFormat : std::uint8_t
{
    Toml = 0,
    Json = 1,
};

[[nodiscard]] std::uint16_t ComputeBof3SaveChecksum(std::span<const std::uint8_t> block);
[[nodiscard]] bool VerifyBof3SaveChecksum(std::span<const std::uint8_t> block);
void UpdateBof3SaveChecksum(std::span<std::uint8_t> block);

[[nodiscard]] bool ExportMcrSlot(const std::filesystem::path& mcr_path,
                                 const std::filesystem::path& out_path, int slot, SaveFormat format,
                                 std::string& error_out);

[[nodiscard]] bool ImportMcrSlot(const std::filesystem::path& mcr_path,
                                 const std::filesystem::path& in_path, int slot, SaveFormat format,
                                 std::string& error_out);

[[nodiscard]] int RunSaveCli(const Options& options);

} // namespace engine
