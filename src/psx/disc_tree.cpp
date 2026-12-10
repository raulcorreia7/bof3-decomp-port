#include "psx/disc.h"

#include "core/fs.h"
#include "core/log.h"
#include "core/raii.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_map>
#include <utility>
#include <vector>

namespace psx
{
namespace
{
constexpr std::uint32_t kLeadIn = 150;
constexpr std::uint32_t kFramesPerSecond = 75;
constexpr std::uint32_t kSecondsPerMinute = 60;
constexpr std::uint32_t kDecimalBase = 10;
constexpr unsigned kBcdHighShift = 4U;
constexpr std::uint8_t kMode2 = 2;
constexpr std::uint8_t kSubmodeData = 0x08;

constexpr std::size_t kHeaderOffset = 12;
constexpr std::size_t kHeaderModeOffset = 3;
constexpr std::size_t kSubheaderOffset = 16;
constexpr std::size_t kSubheaderBytes = 8;
constexpr std::size_t kDataOffset = 24;

constexpr std::array<std::uint8_t, kHeaderOffset> kSync = {0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
                                                           0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00};

std::uint8_t Bcd(std::uint32_t value)
{
    return static_cast<std::uint8_t>(((value / kDecimalBase) << kBcdHighShift) |
                                     (value % kDecimalBase));
}

using FileHandle = core::UniqueFile;

struct TreeFile
{
    std::string path;
    std::uint32_t lba = 0;
    std::uint32_t size = 0;
};

bool IsXa(const TreeFile& file)
{
    const std::string_view path = file.path;
    return path.ends_with(".STR") && file.size % kXaSectorSize == 0;
}

bool IsDiscContentPath(std::string_view path)
{
    const std::size_t slashes = static_cast<std::size_t>(std::ranges::count(path, '/'));
    if (path.starts_with("BIN/") && slashes == 2)
    {
        return path.ends_with(".EMI") || path.ends_with(".STR") || path.ends_with(".XA");
    }
    if (path.starts_with("LOGO/") && slashes == 1)
    {
        return path.ends_with(".STR") || path.ends_with(".EXE");
    }
    return false;
}

std::pair<std::string_view, std::string_view> SplitDirAndName(std::string_view path)
{
    const std::size_t slash = path.rfind('/');
    if (slash == std::string_view::npos)
    {
        return {{}, path};
    }
    return {path.substr(0, slash), path.substr(slash + 1)};
}

std::uint32_t FileSize(const std::filesystem::path& path)
{
    std::error_code ec;
    const auto bytes = std::filesystem::file_size(path, ec);
    return ec ? 0U : static_cast<std::uint32_t>(bytes);
}

std::map<std::string, std::filesystem::path> IndexFiles(const std::filesystem::path& root)
{
    std::map<std::string, std::filesystem::path> index;
    std::error_code ec;
    for (const auto& entry : std::filesystem::recursive_directory_iterator(root, ec))
    {
        if (entry.is_regular_file(ec))
        {
            const std::string relative = entry.path().lexically_relative(root).generic_string();
            index.emplace(NormalizeDiscPath(relative), entry.path());
        }
    }
    return index;
}

std::vector<std::string> CollectSubfiles(const std::map<std::string, std::uint32_t>& index)
{
    std::vector<std::string> subfiles;
    for (const auto& [path, _] : index)
    {
        if (IsDiscContentPath(path))
        {
            subfiles.push_back(path);
        }
    }
    if (subfiles.empty())
    {
        for (const auto& [path, _] : index)
        {
            if (path.find('/') != std::string::npos)
            {
                subfiles.push_back(path);
            }
        }
    }
    std::ranges::sort(subfiles, [](const std::string& a, const std::string& b)
                      { return SplitDirAndName(a) < SplitDirAndName(b); });
    return subfiles;
}

class CDirectoryDiscFiles final : public IDiscFileSystem
{
public:
    explicit CDirectoryDiscFiles(std::filesystem::path root)
        : m_root(std::move(root)), m_index(IndexFiles(m_root))
    {
    }

    [[nodiscard]] std::vector<DiscFileEntry> Files() const override
    {
        std::vector<DiscFileEntry> entries;
        entries.reserve(m_index.size());
        for (const auto& [path, disk_path] : m_index)
        {
            entries.push_back({.path = path, .size = FileSize(disk_path)});
        }
        return entries;
    }

    std::size_t ReadAt(std::string_view path, std::uint64_t offset,
                       std::span<std::uint8_t> out) override
    {
        if (m_cached_path != path || !m_cached_file)
        {
            const auto found = m_index.find(std::string(path));
            if (found == m_index.end())
            {
                return 0U;
            }
            m_cached_file = core::OpenFile(found->second, "rb");
            if (!m_cached_file)
            {
                m_cached_path.clear();
                return 0U;
            }
            m_cached_path = path;
        }
        if (!core::SeekFile(m_cached_file.get(), static_cast<std::int64_t>(offset)))
        {
            return 0U;
        }
        return std::fread(out.data(), 1U, out.size(), m_cached_file.get());
    }

    [[nodiscard]] std::string Describe() const override
    {
        return "extracted disc " + m_root.string();
    }

private:
    std::filesystem::path m_root;
    std::map<std::string, std::filesystem::path> m_index;
    std::string m_cached_path;
    FileHandle m_cached_file;
};

class CFileDisc final : public IDiscSource
{
public:
    CFileDisc(std::unique_ptr<IDiscFileSystem> source, std::string_view boot_exe)
        : m_source(std::move(source)), m_boot_exe(NormalizeDiscPath(boot_exe))
    {
        for (const DiscFileEntry& entry : m_source->Files())
        {
            m_index.emplace(entry.path, entry.size);
        }
        std::uint32_t next_lba = 0;
        m_files.reserve(m_index.size());
        for (const auto& [path, size] : m_index)
        {
            TreeFile entry{.path = path, .lba = next_lba, .size = size};
            const std::uint32_t unit = IsXa(entry) ? kXaSectorSize : kSectorSize;
            const std::uint32_t sectors = std::max<std::uint32_t>(1U, (size + unit - 1U) / unit);
            m_files.push_back(std::move(entry));
            next_lba += sectors;
        }
        RebuildPathIndex();
    }

    void BindSlotLbas(std::span<const std::uint32_t> slot_lbas) override
    {
        if (slot_lbas.empty())
        {
            return;
        }
        if (slot_lbas.size() < 2)
        {
            core::Log::Warn(
                "disc", "extracted tree slot table has {} entry (need at least 2 for root files)",
                slot_lbas.size());
            return;
        }
        const std::vector<std::string> subfiles = CollectSubfiles(m_index);
        const std::size_t sub_slots = slot_lbas.size() - 2;
        const std::size_t sub_limit = std::min(subfiles.size(), sub_slots);
        if (subfiles.size() != sub_slots)
        {
            core::Log::Warn("disc",
                            "extracted tree has {} subfiles for {} slot LBAs; binding the first {}",
                            subfiles.size(), sub_slots, sub_limit);
        }
        std::vector<TreeFile> bound;
        bound.reserve(sub_limit + 2);
        for (std::size_t i = 0; i < sub_limit; ++i)
        {
            bound.push_back({.path = subfiles[i],
                             .lba = slot_lbas[i],
                             .size = m_index.at(subfiles[i])});
        }
        BindRoot(bound, m_index, "SYSTEM.CNF", slot_lbas[slot_lbas.size() - 2]);
        if (!m_boot_exe.empty())
        {
            BindRoot(bound, m_index, m_boot_exe, slot_lbas[slot_lbas.size() - 1]);
        }
        std::ranges::sort(bound, {}, &TreeFile::lba);
        m_files = std::move(bound);
        RebuildPathIndex();
    }

    std::optional<DiscFile> Find(std::string_view path) override
    {
        const std::string want = NormalizeDiscPath(path);
        const auto it = m_path_to_file.find(want);
        if (it == m_path_to_file.end())
        {
            return std::nullopt;
        }
        const TreeFile& file = m_files[it->second];
        const std::uint32_t size = IsXa(file) ? file.size / kXaSectorSize * kSectorSize : file.size;
        return DiscFile{.lba = file.lba, .size = size};
    }

    std::span<const std::uint8_t>
    SectorView(std::uint32_t lba, std::span<std::uint8_t, kRawSectorSize> scratch) override
    {
        const auto next = std::ranges::upper_bound(m_files, lba, {}, &TreeFile::lba);
        if (next == m_files.begin())
        {
            return {};
        }

        const TreeFile& file = *std::prev(next);
        const std::uint32_t unit = IsXa(file) ? kXaSectorSize : kSectorSize;
        const std::uint64_t offset = static_cast<std::uint64_t>(lba - file.lba) * unit;
        if (offset >= file.size)
        {
            return {};
        }

        std::array<std::uint8_t, kXaSectorSize> payload{};
        const std::size_t want_bytes =
            static_cast<std::size_t>(std::min<std::uint64_t>(file.size - offset, unit));
        const std::size_t got_bytes =
            m_source->ReadAt(file.path, offset, std::span(payload).first(want_bytes));
        if (got_bytes == 0U)
        {
            return {};
        }

        ComposeSector(lba, std::span<const std::uint8_t>(payload.data(), got_bytes),
                      scratch.data());
        return scratch;
    }

    bool ReadSector(std::uint32_t lba, std::uint8_t* raw) override
    {
        return raw != nullptr &&
               !SectorView(lba, std::span<std::uint8_t, kRawSectorSize>(raw, kRawSectorSize))
                    .empty();
    }

    [[nodiscard]] std::uint32_t TotalSectors() const override
    {
        std::uint32_t end_lba = 0U;
        for (const TreeFile& file : m_files)
        {
            const std::uint32_t unit = IsXa(file) ? kXaSectorSize : kSectorSize;
            const std::uint32_t sectors =
                std::max<std::uint32_t>(1U, (file.size + unit - 1U) / unit);
            end_lba = std::max(end_lba, file.lba + sectors);
        }
        return end_lba;
    }

    [[nodiscard]] std::string Describe() const override
    {
        return m_source->Describe();
    }

private:
    static void BindRoot(std::vector<TreeFile>& bound,
                         const std::map<std::string, std::uint32_t>& index,
                         std::string_view path, std::uint32_t lba)
    {
        const auto found = index.find(std::string(path));
        if (found == index.end())
        {
            return;
        }
        bound.push_back({.path = std::string(path), .lba = lba, .size = found->second});
    }

    void RebuildPathIndex()
    {
        m_path_to_file.clear();
        m_path_to_file.reserve(m_files.size());
        for (std::size_t i = 0; i < m_files.size(); ++i)
        {
            m_path_to_file.emplace(m_files[i].path, i);
        }
    }

    std::unique_ptr<IDiscFileSystem> m_source;
    std::string m_boot_exe;
    std::map<std::string, std::uint32_t> m_index;
    std::vector<TreeFile> m_files;
    std::unordered_map<std::string, std::size_t> m_path_to_file;
};

}

bool HoldsExtractedDisc(const std::filesystem::path& folder, std::string_view boot_exe)
{
    const std::string want_exe = NormalizeDiscPath(boot_exe);
    if (want_exe.empty())
    {
        return false;
    }
    bool has_cnf = false;
    bool has_exe = false;
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(folder, ec))
    {
        const std::string name = NormalizeDiscPath(entry.path().filename().string());
        has_cnf = has_cnf || name == "SYSTEM.CNF";
        has_exe = has_exe || name == want_exe;
    }
    return has_cnf && has_exe;
}

std::unique_ptr<IDiscSource> OpenFileDisc(std::unique_ptr<IDiscFileSystem> files,
                                          std::string_view boot_exe)
{
    if (!files)
    {
        return nullptr;
    }
    return std::make_unique<CFileDisc>(std::move(files), boot_exe);
}

std::unique_ptr<IDiscSource> OpenExtractedTree(const std::filesystem::path& root,
                                               std::string_view boot_exe)
{
    return OpenFileDisc(std::make_unique<CDirectoryDiscFiles>(root), boot_exe);
}

void ComposeSector(std::uint32_t lba, std::span<const std::uint8_t> payload, std::uint8_t* raw)
{
    std::memset(raw, 0, kRawSectorSize);
    std::memcpy(raw, kSync.data(), kSync.size());

    const std::uint32_t frames = lba + kLeadIn;
    raw[kHeaderOffset + 0] = Bcd(frames / (kSecondsPerMinute * kFramesPerSecond));
    raw[kHeaderOffset + 1] = Bcd(frames / kFramesPerSecond % kSecondsPerMinute);
    raw[kHeaderOffset + 2] = Bcd(frames % kFramesPerSecond);
    raw[kHeaderOffset + kHeaderModeOffset] = kMode2;

    if (payload.size() == kXaSectorSize)
    {
        std::memcpy(raw + kSubheaderOffset, payload.data(), kXaSectorSize);
        return;
    }

    const std::array<std::uint8_t, kSubheaderBytes> subheader = {0, 0, kSubmodeData, 0,
                                                                 0, 0, kSubmodeData, 0};
    std::memcpy(raw + kSubheaderOffset, subheader.data(), subheader.size());
    std::memcpy(raw + kDataOffset, payload.data(),
                std::min<std::size_t>(payload.size(), kSectorSize));
}

}
