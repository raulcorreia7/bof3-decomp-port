#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace core
{
class Arena;
}

namespace psx
{
inline constexpr std::uint32_t kRawSectorSize = 2352;
inline constexpr std::uint32_t kSectorSize = 2048;
inline constexpr std::uint32_t kXaSectorSize = 2336;

struct DiscCacheStats
{
    std::uint64_t hits = 0;
    std::uint64_t misses = 0;

    [[nodiscard]] double HitRatePct() const noexcept
    {
        const std::uint64_t total = hits + misses;
        if (total == 0U)
        {
            return 0.0;
        }
        return (static_cast<double>(hits) * 100.0) / static_cast<double>(total);
    }
};

struct DiscFile
{
    std::uint32_t lba;
    std::uint32_t size;
};

// A read-only, path-addressed snapshot of disc files. Paths are normalized using
// NormalizeDiscPath. Providers expose raw file bytes (including XA subheaders).
struct DiscFileEntry
{
    std::string path;
    std::uint32_t size;
};

class IDiscFileSystem
{
public:
    virtual ~IDiscFileSystem() = default;

    [[nodiscard]] virtual std::vector<DiscFileEntry> Files() const = 0;
    virtual std::size_t ReadAt(std::string_view path, std::uint64_t offset,
                               std::span<std::uint8_t> out) = 0;
    [[nodiscard]] virtual std::string Describe() const = 0;
};

class IDiscSource
{
public:
    IDiscSource() = default;
    IDiscSource(const IDiscSource&) = delete;
    IDiscSource& operator=(const IDiscSource&) = delete;
    virtual ~IDiscSource() = default;

    virtual std::optional<DiscFile> Find(std::string_view path) = 0;

    virtual bool ReadSector(std::uint32_t lba, std::uint8_t* raw) = 0;

    /// Returns a read-only view of @p lba (zero-copy when memory-mapped; uses @p scratch
    /// otherwise).
    virtual std::span<const std::uint8_t>
    SectorView(std::uint32_t lba, std::span<std::uint8_t, kRawSectorSize> scratch)
    {
        return ReadSector(lba, scratch.data()) ? std::span<const std::uint8_t>(scratch)
                                               : std::span<const std::uint8_t>{};
    }

    virtual void BindSlotLbas(std::span<const std::uint32_t> /*slot_lbas*/) {}

    [[nodiscard]] virtual std::filesystem::path Cue() const { return {}; }

    [[nodiscard]] virtual std::uint32_t TotalSectors() const { return 0U; }

    [[nodiscard]] virtual DiscCacheStats CacheStats() const { return {}; }

    [[nodiscard]] virtual std::string Describe() const = 0;

    std::optional<std::vector<std::uint8_t>> ReadFile(std::string_view path);
};

std::unique_ptr<IDiscSource> OpenCueImage(const std::filesystem::path& cue);

bool HoldsExtractedDisc(const std::filesystem::path& folder, std::string_view boot_exe);

// Adapt a virtual file tree to the legacy sector-based disc interface.
std::unique_ptr<IDiscSource> OpenFileDisc(std::unique_ptr<IDiscFileSystem> files,
                                          std::string_view boot_exe);

std::unique_ptr<IDiscSource> OpenExtractedTree(const std::filesystem::path& root,
                                               std::string_view boot_exe);

std::unique_ptr<IDiscSource> LocateDisc(std::span<const std::filesystem::path> candidates,
                                        std::string_view boot_exe);

void ComposeSector(std::uint32_t lba, std::span<const std::uint8_t> payload, std::uint8_t* raw);

std::string NormalizeDiscPath(std::string_view path);
std::string_view NormalizeDiscPathInto(std::string_view path, core::Arena& arena) noexcept;
[[nodiscard]] std::optional<std::string> SerialInSystemCnf(std::string_view text);

struct DiscVerifyResult
{
    bool ok = false;
    std::optional<std::string> found_serial;
    std::string reason;
};

[[nodiscard]] DiscVerifyResult VerifyDisc(IDiscSource& disc, std::string_view expected_serial,
                                          std::string_view boot_exe);

}
