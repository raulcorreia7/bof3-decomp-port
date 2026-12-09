#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string_view>
#include <vector>

namespace psx
{

inline constexpr std::size_t kArenaCount = 16U;
inline constexpr std::size_t kArenaAlign = 16U;
inline constexpr std::uint32_t kArenaRangeBase = 0x80010000U;
inline constexpr std::uint32_t kArenaRangeEnd = 0x80140000U;
inline constexpr std::size_t kArenaTotalBytes = kArenaRangeEnd - kArenaRangeBase;
inline constexpr std::uint32_t kArenaScratchpadBase = 0x1F800000U;
inline constexpr std::size_t kArenaScratchpadBytes = 0x400U;

enum class ArenaId : std::uint8_t
{
    Text = 0,
    GfxPrim = 1,
    AreaHeight = 2,
    Palette = 3,
    PaletteWork = 4,
    PartySprites = 5,
    SaveSlotRow = 6,
    BmagicScripts = 7,
    AreaScripts = 8,
    Scenes = 9,
    Encounter = 10,
    AreaWork = 11,
    BattleScripts = 12,
    AreaCode = 13,
    MapBundle = 14,
    SndHeap = 15,
};

struct ArenaDesc
{
    ArenaId id = ArenaId::Text;
    std::string_view name{};
    std::uint32_t ps1_base = 0U;
    std::uint32_t size = 0U;
};

inline constexpr std::array<ArenaDesc, kArenaCount> kArenaTable{{
    {ArenaId::Text, "text", 0x80010000U, 0x010000U},
    {ArenaId::GfxPrim, "gfx_prim", 0x80020000U, 0x012000U},
    {ArenaId::AreaHeight, "area_height", 0x80032000U, 0x001800U},
    {ArenaId::Palette, "palette", 0x80033800U, 0x004000U},
    {ArenaId::PaletteWork, "palette_work", 0x80037800U, 0x004000U},
    {ArenaId::PartySprites, "party_sprites", 0x8003B800U, 0x086EA0U},
    {ArenaId::SaveSlotRow, "save_slot_row", 0x800C26A0U, 0x001160U},
    {ArenaId::BmagicScripts, "bmagic_scripts", 0x800C3800U, 0x010000U},
    {ArenaId::AreaScripts, "area_scripts", 0x800D3800U, 0x010000U},
    {ArenaId::Scenes, "scenes", 0x800E3800U, 0x000800U},
    {ArenaId::Encounter, "encounter", 0x800E4000U, 0x000800U},
    {ArenaId::AreaWork, "area_work", 0x800E4800U, 0x00C000U},
    {ArenaId::BattleScripts, "battle_scripts", 0x800F0800U, 0x004800U},
    {ArenaId::AreaCode, "area_code", 0x800F5000U, 0x00F000U},
    {ArenaId::MapBundle, "map_bundle", 0x80104000U, 0x016000U},
    {ArenaId::SndHeap, "snd_heap", 0x8011A000U, 0x026000U},
}};

class MemoryArenas
{
public:
    MemoryArenas() noexcept = default;

    void Reset() noexcept;
    void BindExternal(std::uint8_t* slab, std::uint8_t* scratchpad) noexcept;

    [[nodiscard]] bool HasOwnSlab() const noexcept { return m_slab != nullptr; }

    [[nodiscard]] std::span<std::uint8_t> Region(ArenaId id) noexcept;
    [[nodiscard]] std::span<const std::uint8_t> Region(ArenaId id) const noexcept;
    [[nodiscard]] std::span<std::uint8_t> Scratchpad() noexcept;
    [[nodiscard]] std::span<const std::uint8_t> Scratchpad() const noexcept;
    [[nodiscard]] std::span<const std::uint8_t> ExternalScratchpad() const noexcept;

    [[nodiscard]] std::uint8_t* Resolve(std::uint32_t ps1_addr) noexcept;
    [[nodiscard]] const std::uint8_t* Resolve(std::uint32_t ps1_addr) const noexcept;
    [[nodiscard]] std::uint32_t GuestAddress(const void* host) const noexcept;

    [[nodiscard]] static constexpr std::size_t SnapshotSize() noexcept
    {
        return kArenaTotalBytes + kArenaScratchpadBytes;
    }

    [[nodiscard]] bool CanonicalizeScratchpad(std::span<std::uint8_t> out) const noexcept;
    [[nodiscard]] bool RestoreCanonicalScratchpad(std::span<const std::uint8_t> in) noexcept;
    [[nodiscard]] bool CaptureSnapshot(std::vector<std::uint8_t>& out) const;
    [[nodiscard]] bool RestoreSnapshot(std::span<const std::uint8_t> in) noexcept;

private:
    struct alignas(kArenaAlign) AlignedBlock
    {
        std::array<std::uint8_t, kArenaAlign> bytes{};
    };

    static constexpr std::size_t kArenaBlockCount = kArenaTotalBytes / kArenaAlign;

    MemoryArenas(std::uint8_t* external_slab, std::uint8_t* external_scratchpad) noexcept;
    friend MemoryArenas& DefaultArenas();
    friend void BindDefaultArenas(std::uint8_t* slab, std::uint8_t* scratchpad) noexcept;

    void EnsureOwnSlab() const;
    [[nodiscard]] std::uint8_t* SlabData() noexcept;
    [[nodiscard]] const std::uint8_t* SlabData() const noexcept;
    [[nodiscard]] std::uint8_t* ScratchpadData() noexcept;
    [[nodiscard]] const std::uint8_t* ScratchpadData() const noexcept;

    mutable std::unique_ptr<AlignedBlock[]> m_slab;
    std::uint8_t* m_external_slab = nullptr;
    alignas(
        kArenaAlign) std::array<std::uint8_t, kArenaScratchpadBytes + kArenaAlign> m_scratchpad{};
    std::uint8_t* m_external_scratchpad = nullptr;
};

[[nodiscard]] MemoryArenas* ActiveArenas();
MemoryArenas* SetActiveArenas(MemoryArenas* arenas) noexcept;
void BindDefaultArenas(std::uint8_t* slab, std::uint8_t* scratchpad) noexcept;

} // namespace psx

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    void* Psx_ArenaBase(std::uint32_t arena_id);
    std::uint32_t Psx_ArenaSize(std::uint32_t arena_id);
    void* Psx_ScratchpadBase(void);
}
// NOLINTEND(readability-identifier-naming)
