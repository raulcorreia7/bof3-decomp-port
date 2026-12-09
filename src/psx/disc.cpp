#include "psx/disc.h"

#include "core/arena.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace psx
{
namespace
{
constexpr std::uint32_t kDataOffset = 24;

std::optional<std::filesystem::path> SingleCueIn(const std::filesystem::path& folder)
{
    std::optional<std::filesystem::path> cue;
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(folder, ec))
    {
        if (entry.path().extension() != ".cue")
        {
            continue;
        }
        if (cue)
        {
            return std::nullopt;
        }
        cue = entry.path();
    }
    return cue;
}

std::unique_ptr<IDiscSource> OpenCandidate(const std::filesystem::path& candidate,
                                           std::string_view boot_exe)
{
    std::error_code ec;
    if (std::filesystem::is_regular_file(candidate, ec) && candidate.extension() == ".cue")
    {
        return OpenCueImage(candidate);
    }
    if (!std::filesystem::is_directory(candidate, ec))
    {
        return nullptr;
    }

    if (HoldsExtractedDisc(candidate, boot_exe))
    {
        return OpenExtractedTree(candidate, boot_exe);
    }
    const auto cue = SingleCueIn(candidate);
    return cue ? OpenCueImage(*cue) : nullptr;
}

}

std::optional<std::vector<std::uint8_t>> IDiscSource::ReadFile(std::string_view path)
{
    const auto file = Find(path);
    if (!file)
    {
        return std::nullopt;
    }

    std::vector<std::uint8_t> data(file->size);
    std::array<std::uint8_t, kRawSectorSize> scratch{};
    for (std::uint32_t offset = 0; offset < file->size; offset += kSectorSize)
    {
        const std::span<const std::uint8_t> view =
            SectorView(file->lba + (offset / kSectorSize), scratch);
        if (view.empty())
        {
            return std::nullopt;
        }
        const std::uint32_t count = std::min(kSectorSize, file->size - offset);
        std::copy_n(view.data() + kDataOffset, count, data.data() + offset);
    }
    return data;
}

std::unique_ptr<IDiscSource> LocateDisc(std::span<const std::filesystem::path> candidates,
                                        std::string_view boot_exe)
{
    for (const std::filesystem::path& candidate : candidates)
    {
        if (candidate.empty())
        {
            continue;
        }
        if (auto source = OpenCandidate(candidate, boot_exe))
        {
            return source;
        }
    }
    return nullptr;
}

std::string_view NormalizeDiscPathInto(std::string_view path, core::Arena& arena) noexcept
{
    if (const std::size_t version = path.find(';'); version != std::string_view::npos)
    {
        path = path.substr(0, version);
    }
    while (!path.empty() && (path.front() == '/' || path.front() == '\\'))
    {
        path.remove_prefix(1U);
    }
    char* dst = arena.Alloc<char>(path.size() + 1U);
    if (dst == nullptr)
    {
        return {};
    }
    for (std::size_t i = 0; i < path.size(); ++i)
    {
        const char c = path[i];
        dst[i] = c == '\\' ? '/' : static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    }
    dst[path.size()] = '\0';
    return {dst, path.size()};
}

std::string NormalizeDiscPath(std::string_view path)
{
    constexpr std::size_t kPathScratchBytes = 512U;
    core::StackArena<kPathScratchBytes> scratch;
    if (const std::string_view normalized = NormalizeDiscPathInto(path, scratch.Get());
        !normalized.empty() || path.empty())
    {
        return std::string(normalized);
    }
    if (const std::size_t version = path.find(';'); version != std::string_view::npos)
    {
        path = path.substr(0, version);
    }

    std::string out;
    out.reserve(path.size());
    for (const char c : path)
    {
        const auto byte = static_cast<unsigned char>(c);
        out += c == '\\' ? '/' : static_cast<char>(std::toupper(byte));
    }

    out.erase(0, out.find_first_not_of('/'));
    return out;
}

}
