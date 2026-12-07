#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace bof3::utils {

namespace detail {

constexpr bool HasRoom(std::size_t size, std::size_t offset, std::size_t width) noexcept {
    return offset <= size && (size - offset) >= width;
}

}  // namespace detail

[[nodiscard]] constexpr std::uint16_t ReadLe16(const std::uint8_t* bytes) noexcept {
    return static_cast<std::uint16_t>(static_cast<unsigned>(bytes[0]) |
                                      (static_cast<unsigned>(bytes[1]) << 8U));
}

[[nodiscard]] constexpr std::uint32_t ReadLe32(const std::uint8_t* bytes) noexcept {
    return static_cast<std::uint32_t>(bytes[0]) | (static_cast<std::uint32_t>(bytes[1]) << 8U) |
           (static_cast<std::uint32_t>(bytes[2]) << 16U) |
           (static_cast<std::uint32_t>(bytes[3]) << 24U);
}

[[nodiscard]] constexpr std::uint64_t ReadLe64(const std::uint8_t* bytes) noexcept {
    return static_cast<std::uint64_t>(ReadLe32(bytes)) |
           (static_cast<std::uint64_t>(ReadLe32(bytes + 4)) << 32U);
}

[[nodiscard]] constexpr std::uint16_t ReadBe16(const std::uint8_t* bytes) noexcept {
    return static_cast<std::uint16_t>((static_cast<unsigned>(bytes[0]) << 8U) |
                                      static_cast<unsigned>(bytes[1]));
}

[[nodiscard]] constexpr std::uint32_t ReadBe32(const std::uint8_t* bytes) noexcept {
    return (static_cast<std::uint32_t>(bytes[0]) << 24U) |
           (static_cast<std::uint32_t>(bytes[1]) << 16U) |
           (static_cast<std::uint32_t>(bytes[2]) << 8U) | static_cast<std::uint32_t>(bytes[3]);
}

[[nodiscard]] constexpr std::uint64_t ReadBe64(const std::uint8_t* bytes) noexcept {
    return (static_cast<std::uint64_t>(ReadBe32(bytes)) << 32U) |
           static_cast<std::uint64_t>(ReadBe32(bytes + 4));
}

[[nodiscard]] constexpr std::optional<std::uint16_t> TryReadLe16(
    std::span<const std::uint8_t> bytes, std::size_t offset = 0) noexcept {
    if (!detail::HasRoom(bytes.size(), offset, 2)) {
        return std::nullopt;
    }
    return ReadLe16(bytes.data() + offset);
}

[[nodiscard]] constexpr std::optional<std::uint32_t> TryReadLe32(
    std::span<const std::uint8_t> bytes, std::size_t offset = 0) noexcept {
    if (!detail::HasRoom(bytes.size(), offset, 4)) {
        return std::nullopt;
    }
    return ReadLe32(bytes.data() + offset);
}

[[nodiscard]] constexpr std::optional<std::uint64_t> TryReadLe64(
    std::span<const std::uint8_t> bytes, std::size_t offset = 0) noexcept {
    if (!detail::HasRoom(bytes.size(), offset, 8)) {
        return std::nullopt;
    }
    return ReadLe64(bytes.data() + offset);
}

[[nodiscard]] constexpr std::optional<std::uint16_t> TryReadBe16(
    std::span<const std::uint8_t> bytes, std::size_t offset = 0) noexcept {
    if (!detail::HasRoom(bytes.size(), offset, 2)) {
        return std::nullopt;
    }
    return ReadBe16(bytes.data() + offset);
}

[[nodiscard]] constexpr std::optional<std::uint32_t> TryReadBe32(
    std::span<const std::uint8_t> bytes, std::size_t offset = 0) noexcept {
    if (!detail::HasRoom(bytes.size(), offset, 4)) {
        return std::nullopt;
    }
    return ReadBe32(bytes.data() + offset);
}

[[nodiscard]] constexpr std::optional<std::uint64_t> TryReadBe64(
    std::span<const std::uint8_t> bytes, std::size_t offset = 0) noexcept {
    if (!detail::HasRoom(bytes.size(), offset, 8)) {
        return std::nullopt;
    }
    return ReadBe64(bytes.data() + offset);
}

constexpr void WriteLe16(std::uint8_t* out, std::uint16_t value) noexcept {
    out[0] = static_cast<std::uint8_t>(value & 0xFFU);
    out[1] = static_cast<std::uint8_t>((value >> 8U) & 0xFFU);
}

constexpr void WriteLe32(std::uint8_t* out, std::uint32_t value) noexcept {
    out[0] = static_cast<std::uint8_t>(value & 0xFFU);
    out[1] = static_cast<std::uint8_t>((value >> 8U) & 0xFFU);
    out[2] = static_cast<std::uint8_t>((value >> 16U) & 0xFFU);
    out[3] = static_cast<std::uint8_t>((value >> 24U) & 0xFFU);
}

constexpr void WriteLe64(std::uint8_t* out, std::uint64_t value) noexcept {
    WriteLe32(out, static_cast<std::uint32_t>(value & 0xFFFFFFFFULL));
    WriteLe32(out + 4, static_cast<std::uint32_t>(value >> 32U));
}

constexpr void WriteBe16(std::uint8_t* out, std::uint16_t value) noexcept {
    out[0] = static_cast<std::uint8_t>((value >> 8U) & 0xFFU);
    out[1] = static_cast<std::uint8_t>(value & 0xFFU);
}

constexpr void WriteBe32(std::uint8_t* out, std::uint32_t value) noexcept {
    out[0] = static_cast<std::uint8_t>((value >> 24U) & 0xFFU);
    out[1] = static_cast<std::uint8_t>((value >> 16U) & 0xFFU);
    out[2] = static_cast<std::uint8_t>((value >> 8U) & 0xFFU);
    out[3] = static_cast<std::uint8_t>(value & 0xFFU);
}

constexpr void WriteBe64(std::uint8_t* out, std::uint64_t value) noexcept {
    WriteBe32(out, static_cast<std::uint32_t>(value >> 32U));
    WriteBe32(out + 4, static_cast<std::uint32_t>(value & 0xFFFFFFFFULL));
}

[[nodiscard]] constexpr bool TryWriteLe16(std::span<std::uint8_t> out, std::size_t offset,
                                          std::uint16_t value) noexcept {
    if (!detail::HasRoom(out.size(), offset, 2)) {
        return false;
    }
    WriteLe16(out.data() + offset, value);
    return true;
}

[[nodiscard]] constexpr bool TryWriteLe32(std::span<std::uint8_t> out, std::size_t offset,
                                          std::uint32_t value) noexcept {
    if (!detail::HasRoom(out.size(), offset, 4)) {
        return false;
    }
    WriteLe32(out.data() + offset, value);
    return true;
}

[[nodiscard]] constexpr bool TryWriteLe64(std::span<std::uint8_t> out, std::size_t offset,
                                          std::uint64_t value) noexcept {
    if (!detail::HasRoom(out.size(), offset, 8)) {
        return false;
    }
    WriteLe64(out.data() + offset, value);
    return true;
}

[[nodiscard]] constexpr bool TryWriteBe16(std::span<std::uint8_t> out, std::size_t offset,
                                          std::uint16_t value) noexcept {
    if (!detail::HasRoom(out.size(), offset, 2)) {
        return false;
    }
    WriteBe16(out.data() + offset, value);
    return true;
}

[[nodiscard]] constexpr bool TryWriteBe32(std::span<std::uint8_t> out, std::size_t offset,
                                          std::uint32_t value) noexcept {
    if (!detail::HasRoom(out.size(), offset, 4)) {
        return false;
    }
    WriteBe32(out.data() + offset, value);
    return true;
}

[[nodiscard]] constexpr bool TryWriteBe64(std::span<std::uint8_t> out, std::size_t offset,
                                          std::uint64_t value) noexcept {
    if (!detail::HasRoom(out.size(), offset, 8)) {
        return false;
    }
    WriteBe64(out.data() + offset, value);
    return true;
}

}  // namespace bof3::utils
