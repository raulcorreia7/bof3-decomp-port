#include "psx/disc_source.h"

#include "core/endian.h"
#include "core/fs.h"
#include "disc_path.h"

#include <array>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace psx
{
namespace
{
constexpr std::uint32_t kVolumeDescriptorLba = 16;
constexpr std::uint32_t kDataOffset = 24;
constexpr std::uint32_t kRootRecordOffset = 156;

constexpr std::uint32_t kRecordLba = 2;
constexpr std::uint32_t kRecordSize = 10;
constexpr std::uint32_t kRecordNameLength = 32;
constexpr std::uint32_t kRecordName = 33;
constexpr std::string_view kFilePrefix = "FILE ";

struct FileCloser
{
    void operator()(std::FILE* file) const { std::fclose(file); }
};

using File = std::unique_ptr<std::FILE, FileCloser>;
using RawSector = std::array<std::uint8_t, kRawSectorSize>;

DiscFile RecordExtent(const std::uint8_t* record)
{
    return {.lba = core::ReadLe32(record + kRecordLba),
            .size = core::ReadLe32(record + kRecordSize)};
}

std::string RecordName(const std::uint8_t* record)
{
    const auto* name = reinterpret_cast<const char*>(record + kRecordName);
    return NormalizeDiscPath({name, record[kRecordNameLength]});
}

class CCueImage final : public IDiscSource
{
public:
    CCueImage(std::filesystem::path cue, File track, std::uint32_t total_sectors)
        : m_cue(std::move(cue)), m_track(std::move(track)), m_total_sectors(total_sectors)
    {
    }

    std::optional<DiscFile> Find(std::string_view path) override
    {
        RawSector raw{};
        if (!ReadSector(kVolumeDescriptorLba, raw.data()))
        {
            return std::nullopt;
        }

        std::optional<DiscFile> at = RecordExtent(raw.data() + kDataOffset + kRootRecordOffset);
        std::string rest = NormalizeDiscPath(path);
        while (at && !rest.empty())
        {
            const std::size_t slash = rest.find('/');
            at = FindInDirectory(*at, rest.substr(0, slash));
            rest = slash == std::string::npos ? std::string{} : rest.substr(slash + 1);
        }
        return at;
    }

    bool ReadSector(std::uint32_t lba, std::uint8_t* raw) override
    {
        if (m_cache.Lookup(lba, raw))
        {
            return true;
        }
        const std::int64_t offset =
            static_cast<std::int64_t>(lba) * static_cast<std::int64_t>(kRawSectorSize);
        if (!core::SeekFile(m_track.get(), offset))
        {
            return false;
        }
        std::array<std::uint8_t, kSectorReadAheadCount * kRawSectorSize> burst{};
        const std::size_t got =
            std::fread(burst.data(), kRawSectorSize, kSectorReadAheadCount, m_track.get());
        if (got == 0U)
        {
            return false;
        }
        for (std::size_t i = 0; i < got; ++i)
        {
            m_cache.Store(lba + static_cast<std::uint32_t>(i), burst.data() + (i * kRawSectorSize));
        }
        std::memcpy(raw, burst.data(), kRawSectorSize);
        return true;
    }

    [[nodiscard]] std::filesystem::path Cue() const override { return m_cue; }

    [[nodiscard]] std::uint32_t TotalSectors() const override { return m_total_sectors; }

    [[nodiscard]] DiscCacheStats CacheStats() const override { return m_cache.Stats(); }

    [[nodiscard]] std::string Describe() const override { return "disc image " + m_cue.string(); }

private:
    std::optional<DiscFile> FindInDirectory(const DiscFile& directory, std::string_view name)
    {
        RawSector raw{};
        for (std::uint32_t offset = 0; offset < directory.size; offset += kSectorSize)
        {
            if (!ReadSector(directory.lba + (offset / kSectorSize), raw.data()))
            {
                return std::nullopt;
            }

            const std::uint8_t* records = raw.data() + kDataOffset;
            for (std::uint32_t pos = 0; pos < kSectorSize && records[pos] != 0; pos += records[pos])
            {
                if (RecordName(records + pos) == name)
                {
                    return RecordExtent(records + pos);
                }
            }
        }
        return std::nullopt;
    }

    std::filesystem::path m_cue;
    File m_track;
    std::uint32_t m_total_sectors = 0;
    SectorCache m_cache;
};

bool StartsWithAsciiInsensitive(std::string_view text, std::string_view prefix)
{
    if (text.size() < prefix.size())
    {
        return false;
    }
    for (std::size_t i = 0; i < prefix.size(); ++i)
    {
        if (std::toupper(static_cast<unsigned char>(text[i])) !=
            std::toupper(static_cast<unsigned char>(prefix[i])))
        {
            return false;
        }
    }
    return true;
}

std::optional<std::filesystem::path> FirstTrackFile(const std::filesystem::path& cue)
{
    std::ifstream in(cue);
    std::string line;
    while (std::getline(in, line))
    {
        const std::size_t start = line.find_first_not_of(" \t");
        if (start == std::string::npos ||
            !StartsWithAsciiInsensitive(std::string_view(line).substr(start), kFilePrefix))
        {
            continue;
        }

        const std::size_t open = line.find('"', start);
        const std::size_t close =
            open == std::string::npos ? std::string::npos : line.find('"', open + 1);
        if (close == std::string::npos)
        {
            return std::nullopt;
        }
        return cue.parent_path() / line.substr(open + 1, close - open - 1);
    }
    return std::nullopt;
}

}

std::unique_ptr<IDiscSource> OpenCueImage(const std::filesystem::path& cue)
{
    const auto bin = FirstTrackFile(cue);
    if (!bin)
    {
        return nullptr;
    }
    File track(core::OpenFile(*bin, "rb"));
    if (!track)
    {
        return nullptr;
    }
    std::error_code ec;
    const auto bytes = std::filesystem::file_size(*bin, ec);
    const std::uint32_t total_sectors =
        ec ? 0U : static_cast<std::uint32_t>(bytes / kRawSectorSize);
    return std::make_unique<CCueImage>(cue, std::move(track), total_sectors);
}

}
