#pragma once

#include "psx/address_space.h"
#include "psx/gfx_arena.h"

#include "core/platform.h"

#include <cstddef>
#include <cstdint>

namespace psx
{

inline constexpr std::uint32_t kGpuTermAddr = 0x00FFFFFFU;
inline constexpr std::uint32_t kGpuLenMask = 0xFF000000U;
inline constexpr unsigned kGpuLenShift = 24U;
inline constexpr std::size_t kGpuCodeByteOffset = 7;
inline constexpr std::uint32_t kGpuLineTerminator = 0x55555555U;

inline std::uint32_t* GpuWords(void* p)
{
    return static_cast<std::uint32_t*>(p);
}

inline std::uint32_t GpuAddr24(const void* p)
{
#if CORE_PTR32
    const std::uint32_t guest = GuestAddress(p);
    if (InRam(guest))
    {
        return guest & kGpuTermAddr;
    }
#endif
    return ActiveGfxArena()->Encode(p);
}

inline void* GpuDecodeAddr24(std::uint32_t addr24, bool use_ram_direct)
{
    const std::uint32_t masked = addr24 & kGpuTermAddr;
    if (masked == kGpuTermAddr)
    {
        return nullptr;
    }
#if CORE_PTR32
    if (use_ram_direct)
    {
        return HostPointer(kRamBase | masked);
    }
#else
    (void)use_ram_direct;
#endif
    return ActiveGfxArena()->Decode(masked);
}

inline void GpuSetLen(void* p, std::uint32_t len)
{
    GpuWords(p)[0] = (GpuWords(p)[0] & kGpuTermAddr) | (len << kGpuLenShift);
}

inline void GpuSetAddr(void* p, std::uint32_t addr24)
{
    GpuWords(p)[0] = (GpuWords(p)[0] & kGpuLenMask) | (addr24 & kGpuTermAddr);
}

inline void GpuSetCode(void* p, std::uint8_t code)
{
    static_cast<std::uint8_t*>(p)[kGpuCodeByteOffset] = code;
}

inline std::uint8_t GpuGetCode(void* p)
{
    return static_cast<std::uint8_t*>(p)[kGpuCodeByteOffset];
}

inline void GpuSetPrim(void* p, std::uint32_t len, std::uint8_t code)
{
    GpuSetLen(p, len);
    GpuSetCode(p, code);
}

inline void GpuSetLine(void* p, std::uint32_t len, std::uint8_t code)
{
    GpuSetPrim(p, len, code);
    GpuWords(p)[len] = kGpuLineTerminator;
}

}
