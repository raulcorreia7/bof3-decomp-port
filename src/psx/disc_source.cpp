#include "psx/disc_source.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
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
    std::array<std::uint8_t, kRawSectorSize> raw{};
    for (std::uint32_t offset = 0; offset < file->size; offset += kSectorSize)
    {
        if (!ReadSector(file->lba + (offset / kSectorSize), raw.data()))
        {
            return std::nullopt;
        }
        const std::uint32_t count = std::min(kSectorSize, file->size - offset);
        std::copy_n(raw.data() + kDataOffset, count, data.data() + offset);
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

}
