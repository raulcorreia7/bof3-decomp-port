#include "psx/override_disc.h"

#include "psx/disc_source.h"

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
constexpr std::uint32_t kOverrideLbaBase = 0x10000000U;

struct OverrideEntry
{
    std::string disc_path;
    std::filesystem::path host_path;
    std::uint32_t synthetic_lba = 0;
    std::uint32_t byte_size = 0;
    std::uint32_t sector_count = 0;
    bool is_xa = false;
    std::optional<DiscFile> base_file;
    std::uint32_t base_sectors = 0;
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

bool ReadOverrideSectorPayload(const OverrideEntry& entry, std::uint32_t sector_index,
                               std::span<std::uint8_t> out)
{
    const std::uint64_t offset = static_cast<std::uint64_t>(sector_index) * SectorUnit(entry);
    if (offset >= entry.byte_size)
    {
        return false;
    }
    std::FILE* fp = std::fopen(entry.host_path.string().c_str(), "rb");
    if (fp == nullptr)
    {
        return false;
    }
    bool ok = std::fseek(fp, static_cast<long>(offset), SEEK_SET) == 0;
    if (ok)
    {
        const std::size_t got = std::fread(out.data(), 1U, out.size(), fp);
        ok = got > 0U || std::feof(fp) != 0;
    }
    std::fclose(fp);
    return ok;
}

class OverrideDisc final : public DiscSource
{
public:
    OverrideDisc(std::unique_ptr<DiscSource> base, std::filesystem::path mods_dir,
                 const std::map<std::string, std::filesystem::path>& files)
        : m_base(std::move(base)), m_mods_dir(std::move(mods_dir))
    {
        std::uint32_t next_lba = kOverrideLbaBase;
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
                .synthetic_lba = next_lba,
                .byte_size = size,
                .sector_count = sectors,
                .is_xa = xa,
                .base_file = std::nullopt,
                .base_sectors = 0U,
            });
            m_by_path.emplace(disc_path, m_entries.size() - 1U);
            next_lba += sectors;
        }
        RefreshBaseBindings();
    }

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
        if (lba >= kOverrideLbaBase)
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
        RefreshBaseBindings();
    }

    [[nodiscard]] std::filesystem::path Cue() const override { return m_base->Cue(); }

    [[nodiscard]] DiscCacheStats CacheStats() const override { return m_base->CacheStats(); }

    [[nodiscard]] std::string Describe() const override
    {
        return m_base->Describe() + " + mods (" + m_mods_dir.string() + ", " +
               std::to_string(m_entries.size()) + " overrides)";
    }

private:
    void RefreshBaseBindings()
    {
        for (OverrideEntry& entry : m_entries)
        {
            entry.base_file = m_base->Find(entry.disc_path);
            if (entry.base_file)
            {
                entry.base_sectors = std::max<std::uint32_t>(
                    1U, (entry.base_file->size + kSectorSize - 1U) / kSectorSize);
            }
            else
            {
                entry.base_sectors = 0U;
            }
        }
    }

    static bool ComposeOverrideSector(const OverrideEntry& entry, std::uint32_t rel_sector,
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

    bool ReadSyntheticSector(std::uint32_t lba, std::uint8_t* raw) const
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
                lba < entry.base_file->lba + entry.base_sectors)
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
