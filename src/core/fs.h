#pragma once

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace core
{

[[nodiscard]] std::FILE* OpenFile(const std::filesystem::path& file_path, const char* mode);
[[nodiscard]] bool SeekFile(std::FILE* file, std::int64_t offset);

[[nodiscard]] bool EnsureParentDir(const std::filesystem::path& file_path,
                                   std::string* error_out = nullptr);
[[nodiscard]] std::optional<std::vector<std::uint8_t>>
ReadFileBytes(const std::filesystem::path& file_path, std::string* error_out = nullptr);
[[nodiscard]] bool WriteFileAtomic(const std::filesystem::path& file_path,
                                   std::span<const std::uint8_t> data,
                                   std::string* error_out = nullptr);
[[nodiscard]] std::optional<std::ofstream> OpenBinaryOutput(const std::filesystem::path& file_path,
                                                            std::string* error_out = nullptr);

}
