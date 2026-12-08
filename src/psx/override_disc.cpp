#include "psx/override_disc.h"

#include "psx/disc_source.h"

#include "core/fs.h"
#include "disc_path.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace psx
{
namespace
{
constexpr std::size_t kOpenFdCacheCapacity = 8U;

struct FileCloser
{
    void operator()(std::FILE* fp) const noexcept
    {
        if (fp != nullptr)
        {
            std::fclose(fp);
        }
    }
};

using FileHandle = std::unique_ptr<std::FILE, FileCloser>;

struct OverrideEntry
{
    std::string disc_path;
    std::filesystem::path host_path;
    std::uint32_t synthetic_lba = 0;
    std::uint32_t byte_size = 0;
    std::uint32_t sector_count = 0;
    bool is_xa = false;
    std::optional<DiscFile> base_file;
};

bool IsXaOverride(std::string_view disc_path, std::uint32_t byte_size)
{
    const bool xa_ext = disc_path.ends_with(".STR") || disc_path.ends_with(".XA");
    return xa_ext && byte_size > 0U && (byte_size % kXaSectorSize) == 0U;
}

std::uint32_t SectorUnit(const OverrideEntry& entry)
{
    return entry.is_xa ? kXaSectorSize : kSectorSize;
}

std::uint32_t LogicalSize(const OverrideEntry& entry)
{
    return entry.is_xa ? (entry.byte_size / kXaSectorSize) * kSectorSize : entry.byte_size;
}

std::map<std::string, std::filesystem::path> ScanModDirectory(const std::filesystem::path& mods_dir)
{
    std::map<std::string, std::filesystem::path> files;
    std::error_code ec;
    if (mods_dir.empty() || !std::filesystem::is_directory(mods_dir, ec))
    {
        return files;
    }
    for (const auto& entry : std::filesystem::recursive_directory_iterator(mods_dir, ec))
    {
        if (!entry.is_regular_file(ec))
        {
            continue;
        }
        const std::string rel = entry.path().lexically_relative(mods_dir).generic_string();
        const std::string norm = NormalizeDiscPath(rel);
        if (!norm.empty())
        {
            files.emplace(norm, entry.path());
        }
    }
    return files;
}

class OverrideDisc final : public DiscSource
{
public:
    OverrideDisc(std::unique_ptr<DiscSource> base, std::filesystem::path mods_dir,
                 const std::map<std::string, std::filesystem::path>& files)
        : m_base(std::move(base)), m_mods_dir(std::move(mods_dir))
    {
        m_entries.reserve(files.size());
        for (const auto& [disc_path, host_path] : files)
        {
            std::error_code size_ec;
            const auto raw_size = std::filesystem::file_size(host_path, size_ec);
            const std::uint32_t size = size_ec ? 0U : static_cast<std::uint32_t>(raw_size);
            const bool xa = IsXaOverride(disc_path, size);
            const std::uint32_t unit = xa ? kXaSectorSize : kSectorSize;
            const std::uint32_t sectors = std::max<std::uint32_t>(1U, (size + unit - 1U) / unit);
            m_entries.push_back(OverrideEntry{
                .disc_path = disc_path,
                .host_path = host_path,
                .synthetic_lba = 0U,
                .byte_size = size,
                .sector_count = sectors,
                .is_xa = xa,
                .base_file = std::nullopt,
            });
            m_by_path.emplace(disc_path, m_entries.size() - 1U);
        }
        RefreshBaseBindings();
    }

    ~OverrideDisc() override { CloseCachedFiles(); }

    std::optional<DiscFile> Find(std::string_view path) override
    {
        const std::string want = NormalizeDiscPath(path);
        const auto it = m_by_path.find(want);
        if (it != m_by_path.end())
        {
            const OverrideEntry& entry = m_entries[it->second];
            return DiscFile{.lba = entry.synthetic_lba, .size = LogicalSize(entry)};
        }
        return m_base->Find(path);
    }

    bool ReadSector(std::uint32_t lba, std::uint8_t* raw) override
    {
        if (lba >= m_override_lba_base && lba < m_override_lba_end)
        {
            return ReadSyntheticSector(lba, raw);
        }
        if (const OverrideEntry* entry = FindBaseLbaOverride(lba);
            entry != nullptr && entry->base_file.has_value())
        {
            const std::uint32_t rel_sector = lba - entry->base_file->lba;
            return ComposeOverrideSector(*entry, rel_sector, lba, raw);
        }
        return m_base->ReadSector(lba, raw);
    }

    void BindSlotLbas(std::span<const std::uint32_t> slot_lbas) override
    {
        m_base->BindSlotLbas(slot_lbas);
        CloseCachedFiles();
        RefreshBaseBindings();
    }

    [[nodiscard]] std::filesystem::path Cue() const override { return m_base->Cue(); }

    [[nodiscard]] std::uint32_t TotalSectors() const override { return m_override_lba_end; }

    [[nodiscard]] DiscCacheStats CacheStats() const override { return m_base->CacheStats(); }

    [[nodiscard]] std::string Describe() const override
    {
        return m_base->Describe() + " + mods (" + m_mods_dir.string() + ", " +
               std::to_string(m_entries.size()) + " overrides)";
    }

private:
    struct CachedFd
    {
        std::filesystem::path path;
        FileHandle file;
        std::uint64_t last_use = 0;
    };

    void CloseCachedFiles() noexcept
    {
        for (CachedFd& slot : m_fd_cache)
        {
            slot.file.reset();
            slot.path.clear();
            slot.last_use = 0;
        }
    }

    std::FILE* AcquireFile(const std::filesystem::path& path)
    {
        ++m_fd_clock;
        std::size_t victim = 0;
        std::uint64_t oldest = m_fd_cache[0].last_use;
        for (std::size_t i = 0; i < m_fd_cache.size(); ++i)
        {
            if (m_fd_cache[i].file && m_fd_cache[i].path == path)
            {
                m_fd_cache[i].last_use = m_fd_clock;
                return m_fd_cache[i].file.get();
            }
            if (!m_fd_cache[i].file)
            {
                victim = i;
                oldest = 0;
            }
            else if (oldest != 0 && m_fd_cache[i].last_use < oldest)
            {
                oldest = m_fd_cache[i].last_use;
                victim = i;
            }
        }
        FileHandle opened(core::OpenFile(path, "rb"));
        if (!opened)
        {
            return nullptr;
        }
        m_fd_cache[victim].path = path;
        m_fd_cache[victim].file = std::move(opened);
        m_fd_cache[victim].last_use = m_fd_clock;
        return m_fd_cache[victim].file.get();
    }

    bool ReadOverrideSectorPayload(const OverrideEntry& entry, std::uint32_t sector_index,
                                   std::span<std::uint8_t> out)
    {
        const std::uint64_t offset = static_cast<std::uint64_t>(sector_index) * SectorUnit(entry);
        if (offset >= entry.byte_size)
        {
            return false;
        }
        std::FILE* fp = AcquireFile(entry.host_path);
        if (fp == nullptr)
        {
            return false;
        }
        if (!core::SeekFile(fp, static_cast<std::int64_t>(offset)))
        {
            return false;
        }
        const std::size_t got = std::fread(out.data(), 1U, out.size(), fp);
        return got > 0U || std::feof(fp) != 0;
    }

    void RefreshBaseBindings()
    {
        std::uint32_t post_disc_lba = m_base->TotalSectors();
        for (OverrideEntry& entry : m_entries)
        {
            entry.base_file = m_base->Find(entry.disc_path);
            if (entry.base_file)
            {
                const std::uint32_t base_sectors = std::max<std::uint32_t>(
                    1U, (entry.base_file->size + kSectorSize - 1U) / kSectorSize);
                post_disc_lba = std::max(post_disc_lba, entry.base_file->lba + base_sectors);
            }
        }
        m_override_lba_base = post_disc_lba;
        std::uint32_t next_lba = m_override_lba_base;
        for (OverrideEntry& entry : m_entries)
        {
            entry.synthetic_lba = next_lba;
            next_lba += entry.sector_count;
        }
        m_override_lba_end = next_lba;
    }

    bool ComposeOverrideSector(const OverrideEntry& entry, std::uint32_t rel_sector,
                               std::uint32_t target_lba, std::uint8_t* raw)
    {
        std::array<std::uint8_t, kXaSectorSize> payload{};
        const std::uint32_t unit = SectorUnit(entry);
        if (!ReadOverrideSectorPayload(entry, rel_sector, std::span(payload).first(unit)))
        {
            return false;
        }
        ComposeSector(target_lba, std::span(payload).first(unit), raw);
        return true;
    }

    bool ReadSyntheticSector(std::uint32_t lba, std::uint8_t* raw)
    {
        const auto next =
            std::ranges::upper_bound(m_entries, lba, {}, &OverrideEntry::synthetic_lba);
        if (next == m_entries.begin())
        {
            return false;
        }
        const OverrideEntry& entry = *std::prev(next);
        const std::uint32_t rel = lba - entry.synthetic_lba;
        if (rel >= entry.sector_count)
        {
            return false;
        }
        return ComposeOverrideSector(entry, rel, lba, raw);
    }

    [[nodiscard]] const OverrideEntry* FindBaseLbaOverride(std::uint32_t lba) const
    {
        for (const OverrideEntry& entry : m_entries)
        {
            if (entry.base_file && lba >= entry.base_file->lba &&
                lba < entry.base_file->lba + entry.sector_count)
            {
                return &entry;
            }
        }
        return nullptr;
    }

    std::unique_ptr<DiscSource> m_base;
    std::filesystem::path m_mods_dir;
    std::vector<OverrideEntry> m_entries;
    std::map<std::string, std::size_t> m_by_path;
    std::uint32_t m_override_lba_base = 0;
    std::uint32_t m_override_lba_end = 0;
    std::array<CachedFd, kOpenFdCacheCapacity> m_fd_cache{};
    std::uint64_t m_fd_clock = 0;
};

} // namespace

std::size_t CountModFiles(const std::filesystem::path& mods_dir)
{
    return ScanModDirectory(mods_dir).size();
}

std::unique_ptr<DiscSource> WrapWithMods(std::unique_ptr<DiscSource> base,
                                         const std::filesystem::path& mods_dir,
                                         std::size_t* override_count)
{
    if (override_count != nullptr)
    {
        *override_count = 0U;
    }
    if (!base)
    {
        return nullptr;
    }
    const auto files = ScanModDirectory(mods_dir);
    if (files.empty())
    {
        return base;
    }
    if (override_count != nullptr)
    {
        *override_count = files.size();
    }
    return std::make_unique<OverrideDisc>(std::move(base), mods_dir, files);
}

} // namespace psx
