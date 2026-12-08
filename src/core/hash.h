#pragma once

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

} // namespace core
