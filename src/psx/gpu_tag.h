#pragma once

#include "psx/address_space.h"

#include "core/memory.h"

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace psx
{

inline constexpr std::uint64_t kGpuTermAddr = 0x00FFFFFFFFFFFFFFULL;
inline constexpr std::uint64_t kGpuLenMask = 0xFF00000000000000ULL;
inline constexpr unsigned kGpuLenShift = 56U;
inline constexpr std::size_t kGpuTagWords = sizeof(std::uint64_t) / sizeof(std::uint32_t);
inline constexpr std::size_t kGpuCodeByteOffset = sizeof(std::uint64_t) + 3U;
inline constexpr std::uint32_t kGpuLineTerminator = 0x55555555U;

inline std::uint64_t GpuLoadTag(const void* p) noexcept
{
    std::uint64_t tag = 0U;
    core::MemoryCopy(&tag, p, sizeof(tag));
    return tag;
}

inline void GpuStoreTag(void* p, std::uint64_t tag) noexcept
{
    core::MemoryCopy(p, &tag, sizeof(tag));
}

inline std::uint32_t* GpuPayloadWords(void* p) noexcept
{
    return static_cast<std::uint32_t*>(p) + kGpuTagWords;
}

inline const std::uint32_t* GpuPayloadWords(const void* p) noexcept
{
    return static_cast<const std::uint32_t*>(p) + kGpuTagWords;
}

inline std::uint64_t GpuEncodePtr(const void* p) noexcept
{
    if (p == nullptr)
    {
        return kGpuTermAddr;
    }
    return EncodeGpuTagAddress(p);
}

inline void* GpuDecodePtr(std::uint64_t addr) noexcept
{
    return DecodeGpuTagAddress(addr);
}

inline void GpuSetLen(void* p, std::uint32_t len) noexcept
{
    GpuStoreTag(p,
                (GpuLoadTag(p) & kGpuTermAddr) | (static_cast<std::uint64_t>(len) << kGpuLenShift));
}

inline void GpuSetAddr(void* p, std::uint64_t addr) noexcept
{
    GpuStoreTag(p, (GpuLoadTag(p) & kGpuLenMask) | (addr & kGpuTermAddr));
}

inline void GpuSetCode(void* p, std::uint8_t code) noexcept
{
    static_cast<std::uint8_t*>(p)[kGpuCodeByteOffset] = code;
}

inline std::uint8_t GpuGetCode(const void* p) noexcept
{
    return static_cast<const std::uint8_t*>(p)[kGpuCodeByteOffset];
}

inline void GpuSetPrim(void* p, std::uint32_t len, std::uint8_t code) noexcept
{
    GpuSetLen(p, len);
    GpuSetCode(p, code);
}

inline void GpuSetLine(void* p, std::uint32_t len, std::uint8_t code) noexcept
{
    GpuSetPrim(p, len, code);
    GpuPayloadWords(p)[len - 1U] = kGpuLineTerminator;
}

}
