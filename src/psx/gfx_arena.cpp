#include "psx/gfx_arena.h"

#include "core/endian.h"
#include "core/log.h"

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
GfxPacketArena* s_active_gfx_arena = nullptr;

GfxPacketArena& DefaultGfxArena()
{
    static GfxPacketArena s_default_gfx_arena;
    return s_default_gfx_arena;
}
} // namespace

static_assert(GfxPacketArena::kArenaBytes == GfxPacketArena::kFallbackBit);
static_assert(GfxPacketArena::kArenaBytes % GfxPacketArena::kAlign == 0U);
static_assert(GfxPacketArena::kFallbackSlots < GfxPacketArena::kOffsetMask);

GfxPacketArena::GfxPacketArena() : m_storage(std::make_unique<AlignedBlock[]>(kBlockCount)) {}

std::uint8_t* GfxPacketArena::Data() noexcept
{
    return m_storage[0].bytes.data();
}

const std::uint8_t* GfxPacketArena::Data() const noexcept
{
    return m_storage[0].bytes.data();
}

void GfxPacketArena::Reset() noexcept
{
    std::memset(Data(), 0, kArenaBytes);
    m_cursor = 0U;
    ResetFallback();
}

void GfxPacketArena::ResetFallback() noexcept
{
    m_fallback.fill(nullptr);
    m_fallback_count = 0U;
}

void GfxPacketArena::ClearRegions() noexcept
{
    m_regions.fill({});
    m_region_count = 0U;
    m_next_region_tag = kRegionBase;
}

bool GfxPacketArena::RegisterRegion(void* base, std::size_t size) noexcept
{
    if (base == nullptr || size == 0U || m_region_count >= kMaxRegions)
    {
        return false;
    }
    const std::size_t aligned_size = (size + 15U) & ~std::size_t{15U};
    if (aligned_size > static_cast<std::size_t>(kRegionLimit - m_next_region_tag))
    {
        return false;
    }
    m_regions[m_region_count++] = RegisteredRegion{
        .base = static_cast<std::uint8_t*>(base),
        .size = size,
        .tag_base = m_next_region_tag,
    };
    m_next_region_tag += static_cast<std::uint32_t>(aligned_size);
    return true;
}

bool GfxPacketArena::Contains(const void* ptr) const noexcept
{
    if (ptr == nullptr)
    {
        return false;
    }
    const auto addr = reinterpret_cast<std::uintptr_t>(ptr);
    const auto base = reinterpret_cast<std::uintptr_t>(Data());
    return addr >= base && (addr - base) < kArenaBytes;
}

void* GfxPacketArena::Allocate(std::size_t bytes, std::size_t align) noexcept
{
    const std::size_t step = align > 0U ? align : 1U;
    const std::size_t rem = m_cursor % step;
    const std::size_t aligned = rem == 0U ? m_cursor : (m_cursor + (step - rem));
    if (aligned > kArenaBytes || bytes > kArenaBytes - aligned)
    {
        return nullptr;
    }
    void* out = Data() + aligned;
    m_cursor = aligned + bytes;
    return out;
}

std::uint32_t GfxPacketArena::Encode(const void* ptr) noexcept
{
    if (ptr == nullptr)
    {
        return kTermAddr;
    }
    const auto addr = reinterpret_cast<std::uintptr_t>(ptr);
    const auto base = reinterpret_cast<std::uintptr_t>(Data());
    if (addr >= base && (addr - base) < kArenaBytes)
    {
        return static_cast<std::uint32_t>(addr - base) & kOffsetMask;
    }
    for (std::size_t i = 0; i < m_region_count; ++i)
    {
        const RegisteredRegion& r = m_regions[i];
        const auto rbase = reinterpret_cast<std::uintptr_t>(r.base);
        if (addr >= rbase && (addr - rbase) < r.size)
        {
            return r.tag_base + static_cast<std::uint32_t>(addr - rbase);
        }
    }
    for (std::size_t i = 0; i < m_fallback_count; ++i)
    {
        if (m_fallback[i] == ptr)
        {
            return kFallbackBit | static_cast<std::uint32_t>(i);
        }
    }
    if (m_fallback_count >= kFallbackSlots)
    {
        core::Log::Error("gpu", "GfxPacketArena fallback table full ({} slots)", kFallbackSlots);
        return kTermAddr;
    }
    const std::size_t slot = m_fallback_count++;
    m_fallback[slot] = const_cast<void*>(ptr);
    return kFallbackBit | static_cast<std::uint32_t>(slot);
}

void* GfxPacketArena::Decode(std::uint32_t addr24) const noexcept
{
    const std::uint32_t masked = addr24 & kAddrMask;
    if (masked == kTermAddr)
    {
        return nullptr;
    }
    if (masked >= kRegionBase)
    {
        for (std::size_t i = 0; i < m_region_count; ++i)
        {
            const RegisteredRegion& r = m_regions[i];
            if (masked >= r.tag_base && (masked - r.tag_base) < r.size)
            {
                return r.base + (masked - r.tag_base);
            }
        }
        return nullptr;
    }
    if ((masked & kFallbackBit) != 0U)
    {
        const auto slot = static_cast<std::size_t>(masked & kOffsetMask);
        return slot < m_fallback_count ? m_fallback[slot] : nullptr;
    }
    if (masked < kArenaBytes)
    {
        return const_cast<std::uint8_t*>(Data() + masked);
    }
    return nullptr;
}

bool GfxPacketArena::CaptureSnapshot(std::vector<std::uint8_t>& out) const
{
    constexpr std::size_t kHeaderBytes = sizeof(std::uint32_t);
    out.resize(kHeaderBytes + m_cursor);
    core::WriteLe32(out.data(), static_cast<std::uint32_t>(m_cursor));
    if (m_cursor > 0U)
    {
        std::memcpy(out.data() + kHeaderBytes, Data(), m_cursor);
    }
    return true;
}

bool GfxPacketArena::ValidateSnapshot(std::span<const std::uint8_t> in) noexcept
{
    constexpr std::size_t kHeaderBytes = sizeof(std::uint32_t);
    if (in.size() < kHeaderBytes)
    {
        return false;
    }
    const std::uint32_t cursor = core::ReadLe32(in.data());
    return cursor <= kArenaBytes && in.size() == kHeaderBytes + cursor;
}

bool GfxPacketArena::RestoreSnapshot(std::span<const std::uint8_t> in) noexcept
{
    if (!ValidateSnapshot(in))
    {
        return false;
    }
    constexpr std::size_t kHeaderBytes = sizeof(std::uint32_t);
    const std::uint32_t cursor = core::ReadLe32(in.data());
    m_cursor = cursor;
    if (cursor > 0U)
    {
        std::memcpy(Data(), in.data() + kHeaderBytes, cursor);
    }
    ResetFallback();
    return true;
}

GfxPacketArena* ActiveGfxArena()
{
    if (s_active_gfx_arena == nullptr)
    {
        s_active_gfx_arena = &DefaultGfxArena();
    }
    return s_active_gfx_arena;
}

GfxPacketArena* SetActiveGfxArena(GfxPacketArena* arena) noexcept
{
    GfxPacketArena* prev = s_active_gfx_arena;
    s_active_gfx_arena = arena;
    return prev;
}

} // namespace psx

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    std::uint32_t Psyq_EncodePrimAddr(std::uintptr_t ptr_or_addr)
    {
        constexpr std::uintptr_t kFullMask32 = 0xFFFFFFFFU;
        if (ptr_or_addr == psx::GfxPacketArena::kTermAddr || ptr_or_addr == kFullMask32)
        {
            return psx::GfxPacketArena::kTermAddr;
        }
        psx::GfxPacketArena* const arena = psx::ActiveGfxArena();
        const auto* const ptr = reinterpret_cast<const void*>(ptr_or_addr);
        const bool is_encoded_tag =
            ptr_or_addr <= psx::GfxPacketArena::kAddrMask && !arena->Contains(ptr) &&
            (ptr_or_addr < arena->UsedBytes() ||
             (ptr_or_addr >= psx::GfxPacketArena::kRegionBase &&
              arena->Decode(static_cast<std::uint32_t>(ptr_or_addr)) != nullptr));
        if (is_encoded_tag)
        {
            return static_cast<std::uint32_t>(ptr_or_addr);
        }
        return arena->Encode(ptr);
    }

    void* Psyq_DecodePrimAddr(std::uint32_t addr24)
    {
        return psx::ActiveGfxArena()->Decode(addr24);
    }
}
// NOLINTEND(readability-identifier-naming)
