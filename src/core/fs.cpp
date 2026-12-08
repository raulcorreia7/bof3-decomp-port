#include "core/fs.h"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <ios>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <stdio.h> // NOLINT(modernize-deprecated-headers) -- POSIX fseeko
#endif

namespace core
{

std::FILE* OpenFile(const std::filesystem::path& file_path, const char* mode)
{
    if (mode == nullptr)
    {
        return nullptr;
    }
#ifdef _WIN32
    std::wstring wmode;
    for (const char* p = mode; *p != '\0'; ++p)
    {
        wmode.push_back(static_cast<wchar_t>(static_cast<unsigned char>(*p)));
    }
    return _wfopen(file_path.c_str(), wmode.c_str());
#else
    return std::fopen(file_path.c_str(), mode);
#endif
}

bool SeekFile(std::FILE* file, std::int64_t offset)
{
    if (file == nullptr || offset < 0)
    {
        return false;
    }
#ifdef _WIN32
    return _fseeki64(file, offset, SEEK_SET) == 0;
#else
    return fseeko(file, static_cast<off_t>(offset), SEEK_SET) == 0;
#endif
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

bool ReplaceFileAtomic(const std::filesystem::path& from, const std::filesystem::path& to,
                       std::string* error_out)
{
#ifdef _WIN32
    if (MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) ==
        0)
    {
        SetError(error_out, "cannot rename \"" + from.string() + "\" to \"" + to.string() + "\"");
        return false;
    }
    return true;
#else
    std::error_code ec;
    std::filesystem::rename(from, to, ec);
    if (ec)
    {
        SetError(error_out, "cannot rename \"" + from.string() + "\" to \"" + to.string() +
                                "\": " + ec.message());
        return false;
    }
    return true;
#endif
}

bool WriteAllToPath(const std::filesystem::path& path, std::span<const std::uint8_t> data,
                    std::string* error_out)
{
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out.is_open())
    {
        SetError(error_out, "cannot open \"" + path.string() + "\" for writing");
        return false;
    }
    if (!data.empty())
    {
        out.write(reinterpret_cast<const char*>(data.data()),
                  static_cast<std::streamsize>(data.size()));
    }
    out.flush();
    if (!out.good())
    {
        SetError(error_out, "write failed for \"" + path.string() + "\"");
        return false;
    }
    out.close();
    if (out.fail())
    {
        SetError(error_out, "close failed for \"" + path.string() + "\"");
        return false;
    }
    return true;
}

} // namespace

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
    std::ifstream in(file_path, std::ios::binary | std::ios::ate);
    if (!in.is_open())
    {
        SetError(error_out, "cannot open \"" + file_path.string() + "\" for reading");
        return std::nullopt;
    }
    const auto end_pos = in.tellg();
    if (end_pos < 0)
    {
        SetError(error_out, "cannot determine size of \"" + file_path.string() + "\"");
        return std::nullopt;
    }
    const auto raw_size = static_cast<std::uint64_t>(end_pos);
    if (raw_size > std::numeric_limits<std::size_t>::max() ||
        raw_size > static_cast<std::uint64_t>(std::numeric_limits<std::streamsize>::max()))
    {
        SetError(error_out, "file \"" + file_path.string() + "\" is too large to read into memory");
        return std::nullopt;
    }
    const auto size = static_cast<std::size_t>(raw_size);
    std::vector<std::uint8_t> bytes(size);
    if (size > 0)
    {
        in.seekg(0, std::ios::beg);
        in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(size));
        if (!in || in.gcount() != static_cast<std::streamsize>(size))
        {
            SetError(error_out, "short read on \"" + file_path.string() + "\"");
            return std::nullopt;
        }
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
    tmp_path += ".tmp";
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

std::optional<std::ofstream> OpenBinaryOutput(const std::filesystem::path& file_path,
                                              std::string* error_out)
{
    if (!EnsureParentDir(file_path, error_out))
    {
        return std::nullopt;
    }
    std::ofstream out(file_path, std::ios::binary | std::ios::trunc);
    if (!out.is_open())
    {
        SetError(error_out, "cannot open \"" + file_path.string() + "\" for writing");
        return std::nullopt;
    }
    return out;
}

}
