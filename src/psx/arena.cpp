#include "psx/arena.h"

#include "psx/address_space.h"

#include "core/endian.h"
#include "core/memory.h"
#include "platform/platform.h"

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
constexpr std::uint32_t kScratchAfterAreaLoadPs1Offset = 0x14U;
constexpr std::uint32_t kScratchAfterSelfPs1Offset = 0x48U;
#if CORE_PTR32
constexpr std::uint32_t kScratchPtrDelta1 = 0U;
constexpr std::uint32_t kScratchPtrDelta2 = 0U;
#else
constexpr std::uint32_t kScratchPtrDelta1 = 4U;
constexpr std::uint32_t kScratchPtrDelta2 = 8U;
#endif
constexpr std::uint32_t kScratchAfterAreaLoadHostOffset =
    kScratchAfterAreaLoadPs1Offset + kScratchPtrDelta1;
constexpr std::uint32_t kScratchAfterSelfHostOffset =
    kScratchAfterSelfPs1Offset + kScratchPtrDelta2;
constexpr std::size_t kScratchCellsBytes = 0x10U;
constexpr std::size_t kScratchVectorsBytes = 0x30U;
constexpr std::size_t kScratchTailBytes = 0x3B8U;
constexpr std::size_t kScratchPs1AreaLoadOff = 0x10U;
constexpr std::size_t kScratchPs1VecOff = 0x14U;
constexpr std::size_t kScratchPs1SelfOff = 0x44U;
constexpr std::size_t kScratchPs1TailOff = 0x48U;
constexpr std::size_t kScratchHostAreaLoadOff = 0x10U;
constexpr std::size_t kScratchHostVecOff = kScratchPs1VecOff + kScratchPtrDelta1;
constexpr std::size_t kScratchHostSelfOff = kScratchPs1SelfOff + kScratchPtrDelta1;
constexpr std::size_t kScratchHostTailOff = kScratchPs1TailOff + kScratchPtrDelta2;

std::uint32_t PackScratchPointerSlot(const std::uint8_t* slot) noexcept
{
    std::uintptr_t val = 0U;
    core::MemoryCopy(&val, slot, sizeof(val));
    if (val == 0U)
    {
        return 0U;
    }
    if (const std::uint32_t guest = PackableGuestAddress(reinterpret_cast<const void*>(val));
        guest != 0U)
    {
        return guest;
    }
    return core::ReadLe32(slot);
}

void UnpackScratchPointerSlot(std::uint32_t token, std::uint8_t* slot) noexcept
{
    std::uintptr_t val = 0U;
    if (token != 0U)
    {
        if (std::uint8_t* host = HostPointer(token); host != nullptr)
        {
            val = reinterpret_cast<std::uintptr_t>(host);
        }
        else
        {
            val = static_cast<std::uintptr_t>(token);
        }
    }
    core::MemoryCopy(slot, &val, sizeof(val));
}
}

MemoryArenas& DefaultArenas()
{
    static MemoryArenas s_default_arenas;
    return s_default_arenas;
}

void MemoryArenas::BindExternal(std::uint8_t* slab, std::uint8_t* scratchpad) noexcept
{
    m_external_slab = slab;
    m_external_scratchpad = scratchpad;
    if (slab != nullptr)
    {
        m_slab.reset();
    }
}

void BindDefaultArenas(std::uint8_t* slab, std::uint8_t* scratchpad) noexcept
{
    DefaultArenas().BindExternal(slab, scratchpad);
    if (s_active_arenas != nullptr && s_active_arenas != &DefaultArenas())
    {
        s_active_arenas->BindExternal(slab, scratchpad);
    }
}

static_assert(kArenaTotalBytes % kArenaAlign == 0U);
static_assert(kArenaScratchpadBytes % kArenaAlign == 0U);

MemoryArenas::MemoryArenas(std::uint8_t* external_slab, std::uint8_t* external_scratchpad) noexcept
    : m_external_slab(external_slab), m_external_scratchpad(external_scratchpad)
{
}

void MemoryArenas::EnsureOwnSlab() const
{
    if (m_external_slab == nullptr && !m_slab)
    {
        m_slab = std::make_unique<AlignedBlock[]>(kArenaBlockCount);
    }
}

std::uint8_t* MemoryArenas::SlabData() noexcept
{
    EnsureOwnSlab();
    return m_external_slab != nullptr ? m_external_slab : m_slab[0].bytes.data();
}

const std::uint8_t* MemoryArenas::SlabData() const noexcept
{
    EnsureOwnSlab();
    return m_external_slab != nullptr ? m_external_slab : m_slab[0].bytes.data();
}

std::uint8_t* MemoryArenas::ScratchpadData() noexcept
{
    return m_external_scratchpad != nullptr ? m_external_scratchpad : m_scratchpad.data();
}

const std::uint8_t* MemoryArenas::ScratchpadData() const noexcept
{
    return m_external_scratchpad != nullptr ? m_external_scratchpad : m_scratchpad.data();
}

void MemoryArenas::Reset() noexcept
{
    if (m_external_slab != nullptr)
    {
        core::MemorySet(m_external_slab, 0, kArenaTotalBytes);
    }
    else if (m_slab != nullptr)
    {
        core::MemorySet(m_slab[0].bytes.data(), 0, kArenaTotalBytes);
    }
    core::MemorySet(ScratchpadData(), 0, kArenaScratchpadBytes + kArenaAlign);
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
    return {ScratchpadData(), kArenaScratchpadBytes};
}

std::span<const std::uint8_t> MemoryArenas::Scratchpad() const noexcept
{
    return {ScratchpadData(), kArenaScratchpadBytes};
}

std::span<const std::uint8_t> MemoryArenas::ExternalScratchpad() const noexcept
{
    if (m_external_scratchpad == nullptr)
    {
        return {};
    }
    return {m_external_scratchpad, kArenaScratchpadBytes + kArenaAlign};
}

std::uint8_t* MemoryArenas::Resolve(std::uint32_t ps1_addr) noexcept
{
    return const_cast<std::uint8_t*>(static_cast<const MemoryArenas*>(this)->Resolve(ps1_addr));
}

namespace
{
std::uint32_t ScratchGuestToHostOffset(std::uint32_t off, bool external) noexcept
{
    if (!external || off == kArenaScratchpadBytes)
    {
        return off;
    }
    if (off >= kScratchAfterSelfPs1Offset)
    {
        return off + kScratchPtrDelta2;
    }
    if (off >= kScratchAfterAreaLoadPs1Offset)
    {
        return off + kScratchPtrDelta1;
    }
    return off;
}
} // namespace

const std::uint8_t* MemoryArenas::Resolve(std::uint32_t ps1_addr) const noexcept
{
    if (ps1_addr >= kArenaRangeBase && ps1_addr < kArenaRangeEnd)
    {
        return SlabData() + (ps1_addr - kArenaRangeBase);
    }
    if (ps1_addr >= kArenaScratchpadBase &&
        ps1_addr - kArenaScratchpadBase <= kArenaScratchpadBytes)
    {
        const std::uint32_t off = ps1_addr - kArenaScratchpadBase;
        return ScratchpadData() + ScratchGuestToHostOffset(off, m_external_scratchpad != nullptr);
    }
    return nullptr;
}

namespace
{
std::uint32_t ScratchHostToGuestOffset(std::uint32_t host_off, bool external) noexcept
{
    if (!external)
    {
        return host_off;
    }
    if (host_off >= kScratchAfterSelfHostOffset)
    {
        return host_off - kScratchPtrDelta2;
    }
    if (host_off >= kScratchAfterAreaLoadHostOffset)
    {
        return host_off - kScratchPtrDelta1;
    }
    return host_off;
}
} // namespace

std::uint32_t MemoryArenas::GuestAddress(const void* host) const noexcept
{
    const auto addr = reinterpret_cast<std::uintptr_t>(host);
    if (m_external_slab != nullptr || m_slab != nullptr)
    {
        const auto slab_base = reinterpret_cast<std::uintptr_t>(SlabData());
        if (addr >= slab_base && addr - slab_base < kArenaTotalBytes)
        {
            return kArenaRangeBase + static_cast<std::uint32_t>(addr - slab_base);
        }
    }
    const auto sp_base = reinterpret_cast<std::uintptr_t>(ScratchpadData());
    const bool external = m_external_scratchpad != nullptr;
    const std::size_t sp_limit =
        external ? (kArenaScratchpadBytes + kScratchPtrDelta2) : kArenaScratchpadBytes;
    if (addr >= sp_base && addr - sp_base <= sp_limit)
    {
        const auto host_off = static_cast<std::uint32_t>(addr - sp_base);
        return kArenaScratchpadBase + ScratchHostToGuestOffset(host_off, external);
    }
    return 0U;
}

bool MemoryArenas::CanonicalizeScratchpad(std::span<std::uint8_t> out) const noexcept
{
    if (out.size() < kArenaScratchpadBytes)
    {
        return false;
    }
    if (m_external_scratchpad == nullptr)
    {
        core::MemoryCopy(out.data(), ScratchpadData(), kArenaScratchpadBytes);
        return true;
    }
    const std::uint8_t* const ext = m_external_scratchpad;
    core::MemoryCopy(out.data(), ext, kScratchCellsBytes);
    core::WriteInt<std::uint32_t, false>(out.data() + kScratchPs1AreaLoadOff,
                                         PackScratchPointerSlot(ext + kScratchHostAreaLoadOff));
    core::MemoryCopy(out.data() + kScratchPs1VecOff, ext + kScratchHostVecOff,
                     kScratchVectorsBytes);
    core::WriteInt<std::uint32_t, false>(out.data() + kScratchPs1SelfOff,
                                         PackScratchPointerSlot(ext + kScratchHostSelfOff));
    core::MemoryCopy(out.data() + kScratchPs1TailOff, ext + kScratchHostTailOff, kScratchTailBytes);
    return true;
}

bool MemoryArenas::RestoreCanonicalScratchpad(std::span<const std::uint8_t> in) noexcept
{
    if (in.size() != kArenaScratchpadBytes)
    {
        return false;
    }
    if (m_external_scratchpad == nullptr)
    {
        core::MemoryCopy(ScratchpadData(), in.data(), kArenaScratchpadBytes);
        return true;
    }
    std::uint8_t* const ext = m_external_scratchpad;
    core::MemoryCopy(ext, in.data(), kScratchCellsBytes);
    UnpackScratchPointerSlot(core::ReadLe32(in.data() + kScratchPs1AreaLoadOff),
                             ext + kScratchHostAreaLoadOff);
    core::MemoryCopy(ext + kScratchHostVecOff, in.data() + kScratchPs1VecOff, kScratchVectorsBytes);
    UnpackScratchPointerSlot(core::ReadLe32(in.data() + kScratchPs1SelfOff),
                             ext + kScratchHostSelfOff);
    core::MemoryCopy(ext + kScratchHostTailOff, in.data() + kScratchPs1TailOff, kScratchTailBytes);
    return true;
}

bool MemoryArenas::CaptureSnapshot(std::vector<std::uint8_t>& out) const
{
    out.resize(SnapshotSize());
    core::MemoryCopy(out.data(), SlabData(), kArenaTotalBytes);
    return CanonicalizeScratchpad(
        std::span<std::uint8_t>(out.data() + kArenaTotalBytes, kArenaScratchpadBytes));
}

bool MemoryArenas::RestoreSnapshot(std::span<const std::uint8_t> in) noexcept
{
    if (in.size() != SnapshotSize())
    {
        return false;
    }
    core::MemoryCopy(SlabData(), in.data(), kArenaTotalBytes);
    return RestoreCanonicalScratchpad(in.subspan(kArenaTotalBytes, kArenaScratchpadBytes));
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
