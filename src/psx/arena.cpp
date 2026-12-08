#include "psx/arena.h"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <span>
#include <vector>

namespace psx
{
namespace
{
MemoryArenas* s_active_arenas = nullptr;

MemoryArenas& DefaultArenas()
{
    static MemoryArenas s_default_arenas;
    return s_default_arenas;
}
} // namespace

static_assert(kArenaTotalBytes % kArenaAlign == 0U);
static_assert(kArenaScratchpadBytes % kArenaAlign == 0U);

MemoryArenas::MemoryArenas() : m_slab(std::make_unique<AlignedBlock[]>(kArenaBlockCount)) {}

std::uint8_t* MemoryArenas::SlabData() noexcept
{
    return m_slab[0].bytes.data();
}

const std::uint8_t* MemoryArenas::SlabData() const noexcept
{
    return m_slab[0].bytes.data();
}

void MemoryArenas::Reset() noexcept
{
    std::memset(SlabData(), 0, kArenaTotalBytes);
    m_scratchpad.fill(0U);
}

std::span<std::uint8_t> MemoryArenas::Region(ArenaId id) noexcept
{
    const auto view = static_cast<const MemoryArenas*>(this)->Region(id);
    return {const_cast<std::uint8_t*>(view.data()), view.size()};
}

std::span<const std::uint8_t> MemoryArenas::Region(ArenaId id) const noexcept
{
    const auto idx = static_cast<std::size_t>(id);
    if (idx >= kArenaCount)
    {
        return {};
    }
    const ArenaDesc& desc = kArenaTable[idx];
    return {SlabData() + (desc.ps1_base - kArenaRangeBase), desc.size};
}

std::span<std::uint8_t> MemoryArenas::Scratchpad() noexcept
{
    return m_scratchpad;
}

std::span<const std::uint8_t> MemoryArenas::Scratchpad() const noexcept
{
    return m_scratchpad;
}

std::uint8_t* MemoryArenas::Resolve(std::uint32_t ps1_addr) noexcept
{
    return const_cast<std::uint8_t*>(static_cast<const MemoryArenas*>(this)->Resolve(ps1_addr));
}

const std::uint8_t* MemoryArenas::Resolve(std::uint32_t ps1_addr) const noexcept
{
    if (ps1_addr >= kArenaRangeBase && ps1_addr < kArenaRangeEnd)
    {
        return SlabData() + (ps1_addr - kArenaRangeBase);
    }
    if (ps1_addr >= kArenaScratchpadBase && ps1_addr - kArenaScratchpadBase < kArenaScratchpadBytes)
    {
        return m_scratchpad.data() + (ps1_addr - kArenaScratchpadBase);
    }
    return nullptr;
}

std::uint32_t MemoryArenas::GuestAddress(const void* host) const noexcept
{
    const auto addr = reinterpret_cast<std::uintptr_t>(host);
    const auto slab_base = reinterpret_cast<std::uintptr_t>(SlabData());
    if (addr >= slab_base && addr - slab_base < kArenaTotalBytes)
    {
        return kArenaRangeBase + static_cast<std::uint32_t>(addr - slab_base);
    }
    const auto sp_base = reinterpret_cast<std::uintptr_t>(m_scratchpad.data());
    if (addr >= sp_base && addr - sp_base < kArenaScratchpadBytes)
    {
        return kArenaScratchpadBase + static_cast<std::uint32_t>(addr - sp_base);
    }
    return 0U;
}

bool MemoryArenas::CaptureSnapshot(std::vector<std::uint8_t>& out) const
{
    out.resize(SnapshotSize());
    std::memcpy(out.data(), SlabData(), kArenaTotalBytes);
    std::memcpy(out.data() + kArenaTotalBytes, m_scratchpad.data(), kArenaScratchpadBytes);
    return true;
}

bool MemoryArenas::RestoreSnapshot(std::span<const std::uint8_t> in) noexcept
{
    if (in.size() != SnapshotSize())
    {
        return false;
    }
    std::memcpy(SlabData(), in.data(), kArenaTotalBytes);
    std::memcpy(m_scratchpad.data(), in.data() + kArenaTotalBytes, kArenaScratchpadBytes);
    return true;
}

MemoryArenas* ActiveArenas()
{
    if (s_active_arenas == nullptr)
    {
        s_active_arenas = &DefaultArenas();
    }
    return s_active_arenas;
}

MemoryArenas* SetActiveArenas(MemoryArenas* arenas) noexcept
{
    MemoryArenas* prev = s_active_arenas;
    s_active_arenas = arenas;
    return prev;
}

} // namespace psx

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    void* Psx_ArenaBase(std::uint32_t arena_id)
    {
        if (arena_id >= psx::kArenaCount)
        {
            return nullptr;
        }
        return psx::ActiveArenas()->Region(static_cast<psx::ArenaId>(arena_id)).data();
    }

    std::uint32_t Psx_ArenaSize(std::uint32_t arena_id)
    {
        if (arena_id >= psx::kArenaCount)
        {
            return 0U;
        }
        return psx::kArenaTable[arena_id].size;
    }

    void* Psx_ScratchpadBase(void)
    {
        return psx::ActiveArenas()->Scratchpad().data();
    }
}
// NOLINTEND(readability-identifier-naming)
