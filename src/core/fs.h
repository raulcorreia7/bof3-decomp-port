#pragma once

#include "core/raii.h"

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace core
{

class MappedFile
{
public:
    MappedFile() noexcept = default;
    ~MappedFile() noexcept;

    MappedFile(const MappedFile&) = delete;
    MappedFile& operator=(const MappedFile&) = delete;
    MappedFile(MappedFile&& other) noexcept;
    MappedFile& operator=(MappedFile&& other) noexcept;

    [[nodiscard]] static MappedFile Open(const std::filesystem::path& file_path,
                                         bool sequential = false) noexcept;

    void Close() noexcept;

    [[nodiscard]] bool IsOpen() const noexcept { return m_data != nullptr; }

    [[nodiscard]] const std::uint8_t* Data() const noexcept { return m_data; }

    [[nodiscard]] std::size_t Size() const noexcept { return m_size; }

    [[nodiscard]] std::span<const std::uint8_t> Bytes() const noexcept { return {m_data, m_size}; }

private:
    const std::uint8_t* m_data = nullptr;
    std::size_t m_size = 0U;
    void* m_os_handle = nullptr;
};

[[nodiscard]] UniqueFile OpenFile(const std::filesystem::path& file_path, const char* mode);
[[nodiscard]] bool SeekFile(std::FILE* file, std::int64_t offset);

[[nodiscard]] bool EnsureParentDir(const std::filesystem::path& file_path,
                                   std::string* error_out = nullptr);
[[nodiscard]] std::optional<std::vector<std::uint8_t>>
ReadFileBytes(const std::filesystem::path& file_path, std::string* error_out = nullptr);
[[nodiscard]] bool WriteFileAtomic(const std::filesystem::path& file_path,
                                   std::span<const std::uint8_t> data,
                                   std::string* error_out = nullptr);

}
