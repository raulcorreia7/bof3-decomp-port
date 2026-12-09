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
inline constexpr std::size_t kSectorCacheCapacity = 256U;
inline constexpr std::size_t kSectorReadAheadCount = 16U;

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

class SectorCache
{
public:
    static_assert((kSectorCacheCapacity & (kSectorCacheCapacity - 1U)) == 0U,
                  "kSectorCacheCapacity must be a power of two");

    bool Lookup(std::uint32_t lba, std::uint8_t* raw) noexcept
    {
        const Slot& slot = m_slots[lba & kSlotMask];
        if (slot.valid && slot.lba == lba)
        {
            std::memcpy(raw, slot.data.data(), kRawSectorSize);
            ++m_stats.hits;
            return true;
        }
        ++m_stats.misses;
        return false;
    }

    std::uint8_t* SlotDataFor(std::uint32_t lba) noexcept
    {
        Slot& slot = m_slots[lba & kSlotMask];
        slot.lba = lba;
        slot.valid = true;
        return slot.data.data();
    }

    void Store(std::uint32_t lba, const std::uint8_t* raw) noexcept
    {
        std::memcpy(SlotDataFor(lba), raw, kRawSectorSize);
    }

    void Invalidate() noexcept
    {
        for (Slot& slot : m_slots)
        {
            slot.valid = false;
        }
    }

    [[nodiscard]] DiscCacheStats Stats() const noexcept { return m_stats; }

private:
    static constexpr std::uint32_t kSlotMask =
        static_cast<std::uint32_t>(kSectorCacheCapacity - 1U);

    struct Slot
    {
        std::uint32_t lba = 0;
        bool valid = false;
        std::array<std::uint8_t, kRawSectorSize> data{};
    };

    std::array<Slot, kSectorCacheCapacity> m_slots{};
    DiscCacheStats m_stats{};
};

struct DiscFile
{
    std::uint32_t lba;
    std::uint32_t size;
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

    virtual void BindSlotLbas(std::span<const std::uint32_t> /*slot_lbas*/) {}

    [[nodiscard]] virtual std::filesystem::path Cue() const { return {}; }

    [[nodiscard]] virtual std::uint32_t TotalSectors() const { return 0U; }

    [[nodiscard]] virtual DiscCacheStats CacheStats() const { return {}; }

    [[nodiscard]] virtual std::string Describe() const = 0;

    std::optional<std::vector<std::uint8_t>> ReadFile(std::string_view path);
};

std::unique_ptr<IDiscSource> OpenCueImage(const std::filesystem::path& cue);

bool HoldsExtractedDisc(const std::filesystem::path& folder, std::string_view boot_exe);

std::unique_ptr<IDiscSource> OpenExtractedTree(const std::filesystem::path& root,
                                               std::string_view boot_exe);

std::unique_ptr<IDiscSource> LocateDisc(std::span<const std::filesystem::path> candidates,
                                        std::string_view boot_exe);

void ComposeSector(std::uint32_t lba, std::span<const std::uint8_t> payload, std::uint8_t* raw);

std::string NormalizeDiscPath(std::string_view path);
std::string_view NormalizeDiscPathInto(std::string_view path, core::Arena& arena) noexcept;

}
