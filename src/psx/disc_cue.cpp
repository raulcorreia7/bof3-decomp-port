#include "psx/disc.h"

#include "core/arena.h"
#include "core/endian.h"
#include "core/fs.h"
#include "core/raii.h"

#include <algorithm>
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
#include <unordered_map>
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
constexpr std::size_t kMaxFindCacheEntries = 64U;
constexpr std::size_t kPathScratchBytes = 512U;

using File = core::UniqueFile;
using RawSector = std::array<std::uint8_t, kRawSectorSize>;

DiscFile RecordExtent(const std::uint8_t* record) noexcept
{
    return {.lba = core::ReadLe32(record + kRecordLba),
            .size = core::ReadLe32(record + kRecordSize)};
}

std::string_view RecordNameInto(const std::uint8_t* record, core::Arena& arena) noexcept
{
    const auto* name = reinterpret_cast<const char*>(record + kRecordName);
    return NormalizeDiscPathInto({name, record[kRecordNameLength]}, arena);
}

class MappedSectorWindow
{
public:
    void RecordAccess(std::uint32_t lba, std::uint32_t total_sectors) noexcept
    {
        const std::size_t slot = lba & kSlotMask;
        if (m_valid[slot] && m_lbas[slot] == lba)
        {
            ++m_stats.hits;
            return;
        }
        ++m_stats.misses;
        const std::uint32_t end = std::min<std::uint32_t>(
            total_sectors, lba + static_cast<std::uint32_t>(kSectorReadAheadCount));
        for (std::uint32_t s = lba; s < end; ++s)
        {
            const std::size_t idx = s & kSlotMask;
            m_lbas[idx] = s;
            m_valid[idx] = 1U;
        }
    }

    [[nodiscard]] DiscCacheStats Stats() const noexcept { return m_stats; }

private:
    static constexpr std::uint32_t kSlotMask =
        static_cast<std::uint32_t>(kSectorCacheCapacity - 1U);

    std::array<std::uint32_t, kSectorCacheCapacity> m_lbas{};
    std::array<std::uint8_t, kSectorCacheCapacity> m_valid{};
    DiscCacheStats m_stats{};
};

class CCueImage final : public IDiscSource
{
public:
    CCueImage(std::filesystem::path cue, core::MappedFile mapped, File track,
              std::uint32_t total_sectors)
        : m_cue(std::move(cue)), m_mapped(std::move(mapped)), m_track(std::move(track)),
          m_total_sectors(total_sectors),
          m_cache(m_mapped.IsOpen() ? nullptr : std::make_unique<SectorCache>())
    {
    }

    std::optional<DiscFile> Find(std::string_view path) override
    {
        core::StackArena<kPathScratchBytes> path_arena;
        const std::string_view normalized = NormalizeDiscPathInto(path, path_arena.Get());
        const std::string key = (!normalized.empty() || path.empty()) ? std::string(normalized)
                                                                      : NormalizeDiscPath(path);
        if (const auto cached = m_find_cache.find(key); cached != m_find_cache.end())
        {
            return cached->second;
        }

        if (!m_root_dir)
        {
            RawSector raw{};
            if (!ReadSector(kVolumeDescriptorLba, raw.data()))
            {
                return std::nullopt;
            }
            m_root_dir = RecordExtent(raw.data() + kDataOffset + kRootRecordOffset);
        }

        std::optional<DiscFile> at = m_root_dir;
        std::string_view rest = key;
        while (at && !rest.empty())
        {
            const std::size_t slash = rest.find('/');
            at = FindInDirectory(*at, rest.substr(0, slash));
            rest = slash == std::string_view::npos ? std::string_view{} : rest.substr(slash + 1U);
        }
        if (m_find_cache.size() < kMaxFindCacheEntries)
        {
            m_find_cache.emplace(key, at);
        }
        return at;
    }

    bool ReadSector(std::uint32_t lba, std::uint8_t* raw) override
    {
        if (m_mapped.IsOpen())
        {
            const std::size_t offset =
                static_cast<std::size_t>(lba) * static_cast<std::size_t>(kRawSectorSize);
            if (lba >= m_total_sectors || offset + kRawSectorSize > m_mapped.Size())
            {
                return false;
            }
            m_mapped_window.RecordAccess(lba, m_total_sectors);
            std::memcpy(raw, m_mapped.Data() + offset, kRawSectorSize);
            return true;
        }
        if (m_cache->Lookup(lba, raw))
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
            m_cache->Store(lba + static_cast<std::uint32_t>(i),
                           burst.data() + (i * kRawSectorSize));
        }
        std::memcpy(raw, burst.data(), kRawSectorSize);
        return true;
    }

    [[nodiscard]] std::filesystem::path Cue() const override { return m_cue; }

    [[nodiscard]] std::uint32_t TotalSectors() const override { return m_total_sectors; }

    [[nodiscard]] DiscCacheStats CacheStats() const override
    {
        return m_mapped.IsOpen() ? m_mapped_window.Stats() : m_cache->Stats();
    }

    [[nodiscard]] std::string Describe() const override { return "disc image " + m_cue.string(); }

private:
    std::optional<DiscFile> FindInDirectory(const DiscFile& directory, std::string_view name)
    {
        RawSector raw{};
        core::StackArena<kPathScratchBytes> entry_arena;
        for (std::uint32_t offset = 0; offset < directory.size; offset += kSectorSize)
        {
            if (!ReadSector(directory.lba + (offset / kSectorSize), raw.data()))
            {
                return std::nullopt;
            }

            const std::uint8_t* records = raw.data() + kDataOffset;
            for (std::uint32_t pos = 0; pos < kSectorSize && records[pos] != 0; pos += records[pos])
            {
                core::ArenaScope scope(entry_arena.Get());
                if (RecordNameInto(records + pos, entry_arena.Get()) == name)
                {
                    return RecordExtent(records + pos);
                }
            }
        }
        return std::nullopt;
    }

    std::filesystem::path m_cue;
    core::MappedFile m_mapped;
    File m_track;
    std::uint32_t m_total_sectors = 0;
    std::optional<DiscFile> m_root_dir;
    std::unordered_map<std::string, std::optional<DiscFile>> m_find_cache;
    MappedSectorWindow m_mapped_window;
    std::unique_ptr<SectorCache> m_cache;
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
    core::MappedFile mapped = core::MappedFile::Open(*bin, /*sequential=*/true);
    File track;
    std::uint32_t total_sectors = 0U;
    if (mapped.IsOpen())
    {
        total_sectors = static_cast<std::uint32_t>(mapped.Size() / kRawSectorSize);
    }
    else
    {
        track = core::OpenFile(*bin, "rb");
        if (!track)
        {
            return nullptr;
        }
        std::error_code ec;
        const auto bytes = std::filesystem::file_size(*bin, ec);
        total_sectors = ec ? 0U : static_cast<std::uint32_t>(bytes / kRawSectorSize);
    }
    return std::make_unique<CCueImage>(cue, std::move(mapped), std::move(track), total_sectors);
}

}
