#include "core/fs.h"

#include "core/raii.h"
#include "platform/platform.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <format>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace core
{

MappedFile::~MappedFile() noexcept
{
    Close();
}

MappedFile::MappedFile(MappedFile&& other) noexcept
    : m_data(other.m_data), m_size(other.m_size), m_os_handle(other.m_os_handle)
{
    other.m_data = nullptr;
    other.m_size = 0U;
    other.m_os_handle = nullptr;
}

MappedFile& MappedFile::operator=(MappedFile&& other) noexcept
{
    if (this != &other)
    {
        Close();
        m_data = other.m_data;
        m_size = other.m_size;
        m_os_handle = other.m_os_handle;
        other.m_data = nullptr;
        other.m_size = 0U;
        other.m_os_handle = nullptr;
    }
    return *this;
}

MappedFile MappedFile::Open(const std::filesystem::path& file_path, bool sequential) noexcept
{
    MappedFileView view{};
    if (!MapReadOnlyFilePlatform(file_path, view, sequential))
    {
        return {};
    }
    MappedFile out;
    out.m_data = view.data;
    out.m_size = view.size;
    out.m_os_handle = view.os_handle;
    return out;
}

void MappedFile::Close() noexcept
{
    if (m_data != nullptr)
    {
        MappedFileView view{.data = m_data, .size = m_size, .os_handle = m_os_handle};
        UnmapReadOnlyFilePlatform(view);
        m_data = nullptr;
        m_size = 0U;
        m_os_handle = nullptr;
    }
}

UniqueFile OpenFile(const std::filesystem::path& file_path, const char* mode)
{
    return UniqueFile(OpenFilePlatform(file_path, mode));
}

bool SeekFile(std::FILE* file, std::int64_t offset)
{
    return SeekFilePlatform(file, offset);
}

namespace
{

void SetError(std::string* error_out, std::string message)
{
    if (error_out != nullptr)
    {
        *error_out = std::move(message);
    }
}

std::atomic<std::uint64_t> s_atomic_tmp_seq{0U};

bool ReplaceFileAtomic(const std::filesystem::path& from, const std::filesystem::path& to,
                       std::string* error_out)
{
    return ReplaceFileAtomicPlatform(from, to, error_out);
}

bool WriteAllToPath(const std::filesystem::path& path, std::span<const std::uint8_t> data,
                    std::string* error_out)
{
    UniqueFile file = OpenFile(path, "wb");
    if (!file)
    {
        SetError(error_out, "cannot open \"" + path.string() + "\" for writing");
        return false;
    }
    const bool write_ok =
        data.empty() || std::fwrite(data.data(), 1U, data.size(), file.get()) == data.size();
    const bool flush_ok = std::fflush(file.get()) == 0;
    const bool close_ok = std::fclose(file.release()) == 0;
    if (!write_ok || !flush_ok)
    {
        SetError(error_out, "write failed for \"" + path.string() + "\"");
        return false;
    }
    if (!close_ok)
    {
        SetError(error_out, "close failed for \"" + path.string() + "\"");
        return false;
    }
    return true;
}

}

bool EnsureParentDir(const std::filesystem::path& file_path, std::string* error_out)
{
    const std::filesystem::path parent = file_path.parent_path();
    if (parent.empty())
    {
        return true;
    }
    std::error_code ec;
    std::filesystem::create_directories(parent, ec);
    if (ec)
    {
        SetError(error_out, "cannot create directory \"" + parent.string() + "\": " + ec.message());
        return false;
    }
    return true;
}

std::optional<std::vector<std::uint8_t>> ReadFileBytes(const std::filesystem::path& file_path,
                                                       std::string* error_out)
{
    std::error_code ec;
    if (std::filesystem::is_directory(file_path, ec))
    {
        SetError(error_out, "cannot read directory \"" + file_path.string() + "\"");
        return std::nullopt;
    }
    const auto raw_size = std::filesystem::file_size(file_path, ec);
    if (ec)
    {
        SetError(error_out, "cannot open \"" + file_path.string() + "\" for reading");
        return std::nullopt;
    }
    if (raw_size > static_cast<std::uint64_t>(std::numeric_limits<std::size_t>::max()))
    {
        SetError(error_out, "file \"" + file_path.string() + "\" is too large to read into memory");
        return std::nullopt;
    }
    const auto size = static_cast<std::size_t>(raw_size);
    UniqueFile file = OpenFile(file_path, "rb");
    if (!file)
    {
        SetError(error_out, "cannot open \"" + file_path.string() + "\" for reading");
        return std::nullopt;
    }
    std::vector<std::uint8_t> bytes(size);
    const std::size_t got = size > 0U ? std::fread(bytes.data(), 1U, size, file.get()) : 0U;
    if (got != size)
    {
        SetError(error_out, "short read on \"" + file_path.string() + "\"");
        return std::nullopt;
    }
    return bytes;
}

bool WriteFileAtomic(const std::filesystem::path& file_path, std::span<const std::uint8_t> data,
                     std::string* error_out)
{
    if (!EnsureParentDir(file_path, error_out))
    {
        return false;
    }
    std::filesystem::path tmp_path = file_path;
    const std::uint64_t seq = s_atomic_tmp_seq.fetch_add(1U, std::memory_order_relaxed);
    tmp_path += std::format(".tmp.{}", seq);
    if (!WriteAllToPath(tmp_path, data, error_out))
    {
        std::error_code remove_ec;
        std::filesystem::remove(tmp_path, remove_ec);
        return false;
    }
    if (!ReplaceFileAtomic(tmp_path, file_path, error_out))
    {
        std::error_code remove_ec;
        std::filesystem::remove(tmp_path, remove_ec);
        return false;
    }
    return true;
}

}
