#pragma once

#include <concepts>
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

} // namespace core
