#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <vector>

namespace core
{

template <std::unsigned_integral T, bool BigEndian>
[[nodiscard]] constexpr T ReadInt(const std::uint8_t* bytes) noexcept
{
    constexpr unsigned kBitsPerByte = 8U;
    T value = 0;
    for (std::size_t i = 0; i < sizeof(T); ++i)
    {
        const unsigned shift =
            static_cast<unsigned>((BigEndian ? (sizeof(T) - 1 - i) : i) * kBitsPerByte);
        value = static_cast<T>(value | (static_cast<T>(bytes[i]) << shift));
    }
    return value;
}

template <std::unsigned_integral T, bool BigEndian>
constexpr void WriteInt(std::uint8_t* out, T value) noexcept
{
    constexpr unsigned kBitsPerByte = 8U;
    constexpr T kByteMask = 0xFFU;
    for (std::size_t i = 0; i < sizeof(T); ++i)
    {
        const unsigned shift =
            static_cast<unsigned>((BigEndian ? (sizeof(T) - 1 - i) : i) * kBitsPerByte);
        out[i] = static_cast<std::uint8_t>((value >> shift) & kByteMask);
    }
}

template <std::unsigned_integral T, bool BigEndian>
[[nodiscard]] constexpr std::optional<T> TryReadInt(std::span<const std::uint8_t> bytes,
                                                    std::size_t offset = 0) noexcept
{
    if (offset > bytes.size() || (bytes.size() - offset) < sizeof(T))
    {
        return std::nullopt;
    }
    return ReadInt<T, BigEndian>(bytes.data() + offset);
}

template <std::unsigned_integral T, bool BigEndian>
[[nodiscard]] constexpr bool TryWriteInt(std::span<std::uint8_t> out, std::size_t offset,
                                         T value) noexcept
{
    if (offset > out.size() || (out.size() - offset) < sizeof(T))
    {
        return false;
    }
    WriteInt<T, BigEndian>(out.data() + offset, value);
    return true;
}

[[nodiscard]] constexpr std::uint16_t ReadLe16(const std::uint8_t* bytes) noexcept
{
    return ReadInt<std::uint16_t, false>(bytes);
}

[[nodiscard]] constexpr std::uint32_t ReadLe32(const std::uint8_t* bytes) noexcept
{
    return ReadInt<std::uint32_t, false>(bytes);
}

[[nodiscard]] constexpr std::uint64_t ReadLe64(const std::uint8_t* bytes) noexcept
{
    return ReadInt<std::uint64_t, false>(bytes);
}

[[nodiscard]] constexpr std::uint16_t ReadBe16(const std::uint8_t* bytes) noexcept
{
    return ReadInt<std::uint16_t, true>(bytes);
}

[[nodiscard]] constexpr std::uint32_t ReadBe32(const std::uint8_t* bytes) noexcept
{
    return ReadInt<std::uint32_t, true>(bytes);
}

[[nodiscard]] constexpr std::uint64_t ReadBe64(const std::uint8_t* bytes) noexcept
{
    return ReadInt<std::uint64_t, true>(bytes);
}

[[nodiscard]] constexpr std::optional<std::uint16_t>
TryReadLe16(std::span<const std::uint8_t> bytes, std::size_t offset = 0) noexcept
{
    return TryReadInt<std::uint16_t, false>(bytes, offset);
}

[[nodiscard]] constexpr std::optional<std::uint32_t>
TryReadLe32(std::span<const std::uint8_t> bytes, std::size_t offset = 0) noexcept
{
    return TryReadInt<std::uint32_t, false>(bytes, offset);
}

[[nodiscard]] constexpr std::optional<std::uint64_t>
TryReadLe64(std::span<const std::uint8_t> bytes, std::size_t offset = 0) noexcept
{
    return TryReadInt<std::uint64_t, false>(bytes, offset);
}

[[nodiscard]] constexpr std::optional<std::uint16_t>
TryReadBe16(std::span<const std::uint8_t> bytes, std::size_t offset = 0) noexcept
{
    return TryReadInt<std::uint16_t, true>(bytes, offset);
}

[[nodiscard]] constexpr std::optional<std::uint32_t>
TryReadBe32(std::span<const std::uint8_t> bytes, std::size_t offset = 0) noexcept
{
    return TryReadInt<std::uint32_t, true>(bytes, offset);
}

[[nodiscard]] constexpr std::optional<std::uint64_t>
TryReadBe64(std::span<const std::uint8_t> bytes, std::size_t offset = 0) noexcept
{
    return TryReadInt<std::uint64_t, true>(bytes, offset);
}

constexpr void WriteLe16(std::uint8_t* out, std::uint16_t value) noexcept
{
    WriteInt<std::uint16_t, false>(out, value);
}

constexpr void WriteLe32(std::uint8_t* out, std::uint32_t value) noexcept
{
    WriteInt<std::uint32_t, false>(out, value);
}

constexpr void WriteLe64(std::uint8_t* out, std::uint64_t value) noexcept
{
    WriteInt<std::uint64_t, false>(out, value);
}

constexpr void WriteBe16(std::uint8_t* out, std::uint16_t value) noexcept
{
    WriteInt<std::uint16_t, true>(out, value);
}

constexpr void WriteBe32(std::uint8_t* out, std::uint32_t value) noexcept
{
    WriteInt<std::uint32_t, true>(out, value);
}

constexpr void WriteBe64(std::uint8_t* out, std::uint64_t value) noexcept
{
    WriteInt<std::uint64_t, true>(out, value);
}

[[nodiscard]] constexpr bool TryWriteLe16(std::span<std::uint8_t> out, std::size_t offset,
                                          std::uint16_t value) noexcept
{
    return TryWriteInt<std::uint16_t, false>(out, offset, value);
}

[[nodiscard]] constexpr bool TryWriteLe32(std::span<std::uint8_t> out, std::size_t offset,
                                          std::uint32_t value) noexcept
{
    return TryWriteInt<std::uint32_t, false>(out, offset, value);
}

[[nodiscard]] constexpr bool TryWriteLe64(std::span<std::uint8_t> out, std::size_t offset,
                                          std::uint64_t value) noexcept
{
    return TryWriteInt<std::uint64_t, false>(out, offset, value);
}

[[nodiscard]] constexpr bool TryWriteBe16(std::span<std::uint8_t> out, std::size_t offset,
                                          std::uint16_t value) noexcept
{
    return TryWriteInt<std::uint16_t, true>(out, offset, value);
}

[[nodiscard]] constexpr bool TryWriteBe32(std::span<std::uint8_t> out, std::size_t offset,
                                          std::uint32_t value) noexcept
{
    return TryWriteInt<std::uint32_t, true>(out, offset, value);
}

[[nodiscard]] constexpr bool TryWriteBe64(std::span<std::uint8_t> out, std::size_t offset,
                                          std::uint64_t value) noexcept
{
    return TryWriteInt<std::uint64_t, true>(out, offset, value);
}

template <std::unsigned_integral T> void AppendLe(std::vector<std::uint8_t>& out, T value)
{
    std::array<std::uint8_t, sizeof(T)> bytes{};
    WriteInt<T, false>(bytes.data(), value);
    out.insert(out.end(), bytes.begin(), bytes.end());
}

inline void CopyLe16ToNative(std::span<const std::uint8_t> src_le,
                             std::span<std::uint16_t> dst) noexcept
{
    const std::size_t count = std::min(src_le.size() / sizeof(std::uint16_t), dst.size());
    if constexpr (std::endian::native == std::endian::little)
    {
        if (count > 0U)
        {
            std::memcpy(dst.data(), src_le.data(), count * sizeof(std::uint16_t));
        }
    }
    else
    {
        for (std::size_t i = 0U; i < count; ++i)
        {
            dst[i] = ReadLe16(src_le.data() + (i * sizeof(std::uint16_t)));
        }
    }
}

}
