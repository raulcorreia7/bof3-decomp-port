#include "psx/disc.h"

#include "core/arena.h"
#include "core/endian.h"
#include "core/fs.h"
#include "core/memory.h"
#include "core/raii.h"
#include "core/strings.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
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

class CCueImage final : public IDiscSource
{
public:
    CCueImage(std::filesystem::path cue, core::MappedFile mapped, File track,
              std::uint32_t total_sectors)
        : m_cue(std::move(cue)), m_mapped(std::move(mapped)), m_track(std::move(track)),
          m_total_sectors(total_sectors)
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
            RawSector scratch{};
            const std::span<const std::uint8_t> raw = SectorView(kVolumeDescriptorLba, scratch);
            if (raw.empty())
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

    std::span<const std::uint8_t>
    SectorView(std::uint32_t lba, std::span<std::uint8_t, kRawSectorSize> scratch) override
    {
        if (m_mapped.IsOpen())
        {
            const std::size_t offset =
                static_cast<std::size_t>(lba) * static_cast<std::size_t>(kRawSectorSize);
            if (lba >= m_total_sectors || offset + kRawSectorSize > m_mapped.Size())
            {
                return {};
            }
            return {m_mapped.Data() + offset, kRawSectorSize};
        }
        const std::int64_t offset =
            static_cast<std::int64_t>(lba) * static_cast<std::int64_t>(kRawSectorSize);
        if (!core::SeekFile(m_track.get(), offset))
        {
            return {};
        }
        if (std::fread(scratch.data(), kRawSectorSize, 1U, m_track.get()) != 1U)
        {
            return {};
        }
        return scratch;
    }

    bool ReadSector(std::uint32_t lba, std::uint8_t* raw) override
    {
        if (raw == nullptr)
        {
            return false;
        }
        const std::span<std::uint8_t, kRawSectorSize> out(raw, kRawSectorSize);
        const std::span<const std::uint8_t> view = SectorView(lba, out);
        if (view.empty())
        {
            return false;
        }
        if (view.data() != raw)
        {
            core::MemoryCopy(raw, view.data(), kRawSectorSize);
        }
        return true;
    }

    [[nodiscard]] std::filesystem::path Cue() const override { return m_cue; }

    [[nodiscard]] std::uint32_t TotalSectors() const override { return m_total_sectors; }

    [[nodiscard]] std::string Describe() const override { return "disc image " + m_cue.string(); }

private:
    std::optional<DiscFile> FindInDirectory(const DiscFile& directory, std::string_view name)
    {
        RawSector scratch{};
        core::StackArena<kPathScratchBytes> entry_arena;
        for (std::uint32_t offset = 0; offset < directory.size; offset += kSectorSize)
        {
            const std::span<const std::uint8_t> raw =
                SectorView(directory.lba + (offset / kSectorSize), scratch);
            if (raw.empty())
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
};

std::optional<std::filesystem::path> FirstTrackFile(const std::filesystem::path& cue)
{
    const auto bytes = core::ReadFileBytes(cue);
    if (!bytes)
    {
        return std::nullopt;
    }
    const std::string text(bytes->begin(), bytes->end());
    for (const std::string_view line : core::SplitTrimmed(text, '\n'))
    {
        if (!core::StartsWithIgnoreCaseAscii(line, kFilePrefix))
        {
            continue;
        }
        const std::size_t open = line.find('"');
        const std::size_t close =
            open == std::string_view::npos ? std::string_view::npos : line.find('"', open + 1);
        if (close == std::string_view::npos)
        {
            return std::nullopt;
        }
        return cue.parent_path() / std::string(line.substr(open + 1, close - open - 1));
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
