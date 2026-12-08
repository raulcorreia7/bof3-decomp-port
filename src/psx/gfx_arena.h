#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace psx
{

class GfxPacketArena
{
public:
    static constexpr std::size_t kArenaBytes = std::size_t{8U} * 1024U * 1024U;
    static constexpr std::size_t kAlign = 16U;
    static constexpr std::uint32_t kAddrMask = 0x00FFFFFFU;
    static constexpr std::uint32_t kOffsetMask = 0x007FFFFFU;
    static constexpr std::uint32_t kFallbackBit = 0x00800000U;
    static constexpr std::uint32_t kRegionBase = 0x00900000U;
    static constexpr std::uint32_t kRegionLimit = 0x00FFFFF0U;
    static constexpr std::uint32_t kTermAddr = 0x00FFFFFFU;
    static constexpr std::size_t kFallbackSlots = 64U;
    static constexpr std::size_t kMaxRegions = 256U;

    GfxPacketArena();

    void Reset() noexcept;
    void ResetFallback() noexcept;
    void ClearRegions() noexcept;
    bool RegisterRegion(void* base, std::size_t size) noexcept;

    [[nodiscard]] std::uint8_t* Data() noexcept;
    [[nodiscard]] const std::uint8_t* Data() const noexcept;

    [[nodiscard]] static constexpr std::size_t Capacity() noexcept { return kArenaBytes; }

    [[nodiscard]] std::size_t UsedBytes() const noexcept { return m_cursor; }

    [[nodiscard]] std::size_t FallbackCount() const noexcept { return m_fallback_count; }

    [[nodiscard]] bool Contains(const void* ptr) const noexcept;
    [[nodiscard]] void* Allocate(std::size_t bytes, std::size_t align = kAlign) noexcept;

    [[nodiscard]] std::uint32_t Encode(const void* ptr) noexcept;
    [[nodiscard]] void* Decode(std::uint32_t addr24) const noexcept;

    [[nodiscard]] bool CaptureSnapshot(std::vector<std::uint8_t>& out) const;
    [[nodiscard]] static bool ValidateSnapshot(std::span<const std::uint8_t> in) noexcept;
    [[nodiscard]] bool RestoreSnapshot(std::span<const std::uint8_t> in) noexcept;

private:
    struct alignas(kAlign) AlignedBlock
    {
        std::array<std::uint8_t, kAlign> bytes{};
    };

    static constexpr std::size_t kBlockCount = kArenaBytes / kAlign;

    struct RegisteredRegion
    {
        std::uint8_t* base = nullptr;
        std::size_t size = 0U;
        std::uint32_t tag_base = 0U;
    };

    std::unique_ptr<AlignedBlock[]> m_storage;
    std::size_t m_cursor = 0U;
    std::array<void*, kFallbackSlots> m_fallback{};
    std::size_t m_fallback_count = 0U;
    std::array<RegisteredRegion, kMaxRegions> m_regions{};
    std::size_t m_region_count = 0U;
    std::uint32_t m_next_region_tag = kRegionBase;
};

[[nodiscard]] GfxPacketArena* ActiveGfxArena();
GfxPacketArena* SetActiveGfxArena(GfxPacketArena* arena) noexcept;

} // namespace psx

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    std::uint32_t Psyq_EncodePrimAddr(std::uintptr_t ptr_or_addr);
    void* Psyq_DecodePrimAddr(std::uint32_t addr24);
}
// NOLINTEND(readability-identifier-naming)
