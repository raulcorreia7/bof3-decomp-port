#pragma once

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace bof3::utils {

[[nodiscard]] bool EnsureParentDir(const std::filesystem::path& file_path,
                                   std::string* error_out = nullptr);
[[nodiscard]] std::optional<std::vector<std::uint8_t>> ReadFileBytes(
    const std::filesystem::path& file_path, std::string* error_out = nullptr);
[[nodiscard]] bool WriteFileAtomic(const std::filesystem::path& file_path,
                                   std::span<const std::uint8_t> data,
                                   std::string* error_out = nullptr);
[[nodiscard]] std::optional<std::ofstream> OpenBinaryOutput(const std::filesystem::path& file_path,
                                                            std::string* error_out = nullptr);

}  // namespace bof3::utils
