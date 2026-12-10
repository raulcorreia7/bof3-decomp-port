#pragma once

#include "core/endian.h"

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <span>

namespace core
{

inline constexpr std::uint64_t kFnv1a64OffsetBasis = 14695981039346656037ULL;
inline constexpr std::uint64_t kFnv1a64Prime = 1099511628211ULL;

[[nodiscard]] constexpr std::uint64_t Fnv1a64Update(std::uint64_t hash,
                                                    std::span<const std::uint8_t> data) noexcept
{
    for (const std::uint8_t byte : data)
    {
        hash ^= static_cast<std::uint64_t>(byte);
        hash *= kFnv1a64Prime;
    }
    return hash;
}

[[nodiscard]] constexpr std::uint64_t Fnv1a64(std::span<const std::uint8_t> data) noexcept
{
    return Fnv1a64Update(kFnv1a64OffsetBasis, data);
}

template <typename T>
    requires(sizeof(T) == 2U && std::integral<T>)
[[nodiscard]] constexpr std::uint64_t Fnv1a64Le16(std::span<const T> words) noexcept
{
    constexpr std::uint16_t kByteMask = 0xFFU;
    constexpr unsigned kByteShift = 8U;
    std::uint64_t hash = kFnv1a64OffsetBasis;
    for (const T word : words)
    {
        const auto u = static_cast<std::uint16_t>(word);
        hash ^= static_cast<std::uint64_t>(u & kByteMask);
        hash *= kFnv1a64Prime;
        hash ^= static_cast<std::uint64_t>(u >> kByteShift);
        hash *= kFnv1a64Prime;
    }
    return hash;
}

namespace hash_detail
{
inline constexpr std::uint64_t kFastSecret0 = 0xA0761D6478BD642FULL;
inline constexpr std::uint64_t kFastSecret1 = 0xE7037ED1A0B428DBULL;
inline constexpr std::uint64_t kFastSecret2 = 0x8EBC6AF09C88C6E3ULL;
inline constexpr std::uint64_t kFastSecret3 = 0x589965CC75374CC3ULL;
inline constexpr unsigned kHalfBits = 32U;
inline constexpr std::uint64_t kLow32Mask = 0xFFFFFFFFULL;

[[nodiscard]] inline std::uint64_t MulMix64(std::uint64_t lhs, std::uint64_t rhs) noexcept
{
#if defined(__SIZEOF_INT128__)
    __extension__ using UInt128 = unsigned __int128;
    const UInt128 prod = static_cast<UInt128>(lhs) * static_cast<UInt128>(rhs);
    return static_cast<std::uint64_t>(prod) ^ static_cast<std::uint64_t>(prod >> 64U);
#else
    const std::uint64_t lo_a = lhs & kLow32Mask;
    const std::uint64_t hi_a = lhs >> kHalfBits;
    const std::uint64_t lo_b = rhs & kLow32Mask;
    const std::uint64_t hi_b = rhs >> kHalfBits;
    const std::uint64_t ll = lo_a * lo_b;
    const std::uint64_t lh = lo_a * hi_b;
    const std::uint64_t hl = hi_a * lo_b;
    const std::uint64_t hh = hi_a * hi_b;
    const std::uint64_t mid = (ll >> kHalfBits) + (lh & kLow32Mask) + (hl & kLow32Mask);
    const std::uint64_t lo = (ll & kLow32Mask) | (mid << kHalfBits);
    const std::uint64_t hi = hh + (lh >> kHalfBits) + (hl >> kHalfBits) + (mid >> kHalfBits);
    return lo ^ hi;
#endif
}

[[nodiscard]] inline std::uint64_t ReadSmall(const std::uint8_t* p, std::size_t k) noexcept
{
    constexpr unsigned kShiftHi = 56U;
    constexpr unsigned kShiftMid = 32U;
    return (static_cast<std::uint64_t>(p[0]) << kShiftHi) |
           (static_cast<std::uint64_t>(p[k >> 1U]) << kShiftMid) |
           static_cast<std::uint64_t>(p[k - 1U]);
}
}

[[nodiscard]] inline std::uint64_t FastHash64(std::span<const std::uint8_t> data,
                                              std::uint64_t seed = 0ULL) noexcept
{
    using namespace hash_detail;
    constexpr std::size_t kStripeBytes = 48U;
    constexpr std::size_t kChunkBytes = 16U;
    constexpr std::size_t kWordBytes = 8U;
    constexpr std::size_t kHalfWordBytes = 4U;

    const std::uint8_t* p = data.data();
    std::size_t len = data.size();
    seed ^= MulMix64(seed ^ kFastSecret0, kFastSecret1);
    std::uint64_t a = 0ULL;
    std::uint64_t b = 0ULL;

    if (len <= kChunkBytes) [[likely]]
    {
        if (len >= kHalfWordBytes)
        {
            const std::size_t mid = (len >> 3U) << 2U;
            a = (static_cast<std::uint64_t>(ReadLe32(p)) << kHalfBits) | ReadLe32(p + mid);
            b = (static_cast<std::uint64_t>(ReadLe32(p + len - kHalfWordBytes)) << kHalfBits) |
                ReadLe32(p + len - kHalfWordBytes - mid);
        }
        else if (len > 0U)
        {
            a = ReadSmall(p, len);
        }
    }
    else
    {
        std::size_t rem = len;
        if (rem > kStripeBytes)
        {
            std::uint64_t see1 = seed;
            std::uint64_t see2 = seed;
            do
            {
                seed = MulMix64(ReadLe64(p) ^ kFastSecret1, ReadLe64(p + kWordBytes) ^ seed);
                see1 = MulMix64(ReadLe64(p + kChunkBytes) ^ kFastSecret2,
                                ReadLe64(p + kChunkBytes + kWordBytes) ^ see1);
                see2 = MulMix64(ReadLe64(p + (2U * kChunkBytes)) ^ kFastSecret3,
                                ReadLe64(p + (2U * kChunkBytes) + kWordBytes) ^ see2);
                p += kStripeBytes;
                rem -= kStripeBytes;
            } while (rem > kStripeBytes);
            seed ^= see1 ^ see2;
        }
        while (rem > kChunkBytes)
        {
            seed = MulMix64(ReadLe64(p) ^ kFastSecret1, ReadLe64(p + kWordBytes) ^ seed);
            p += kChunkBytes;
            rem -= kChunkBytes;
        }
        a = ReadLe64(p + rem - kChunkBytes);
        b = ReadLe64(p + rem - kWordBytes);
    }

    a ^= kFastSecret1;
    b ^= seed;
    return MulMix64(a ^ b ^ static_cast<std::uint64_t>(len),
                    MulMix64(a, b) ^ kFastSecret1 ^ static_cast<std::uint64_t>(len));
}

} // namespace core
