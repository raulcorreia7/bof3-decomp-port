#pragma once

#include "core/memory.h"

#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <string_view>
#include <type_traits>
#include <vector>

namespace psx
{

inline constexpr std::size_t kSnapshotMagicSize = 8;
inline constexpr std::size_t kChunkIdSize = 4;
inline constexpr std::array<char, kSnapshotMagicSize> kSnapshotMagic = {'B', 'O', 'F', '3',
                                                                        'S', 'N', 'A', 'P'};
inline constexpr std::uint32_t kSnapshotFormatVersion = 1;
inline constexpr std::size_t kSnapshotHeaderSize = 32;
inline constexpr std::size_t kSnapshotChunkHeaderSize = 12;
inline constexpr std::size_t kMaxSnapshotChunkBytes = 64U * 1024U * 1024U;
inline constexpr std::uint32_t kMaxSnapshotChunkCount = 1024U;
inline constexpr std::uint32_t kSnapshotMetaVersion = 1U;
inline constexpr std::size_t kSnapshotMetaBytes = 16U;

struct SnapshotMeta
{
    std::uint32_t abi_version = kSnapshotMetaVersion;
    std::uint32_t pointer_width = static_cast<std::uint32_t>(sizeof(void*));
    std::uint32_t image_count = 0U;
    std::uint32_t frame = 0U;
};

[[nodiscard]] std::array<std::uint8_t, kSnapshotMetaBytes>
EncodeSnapshotMeta(const SnapshotMeta& meta) noexcept;
[[nodiscard]] bool DecodeSnapshotMeta(std::span<const std::uint8_t> data,
                                      SnapshotMeta& out) noexcept;

struct ChunkId
{
    std::array<char, kChunkIdSize> bytes{};

    [[nodiscard]] constexpr std::string_view View() const { return {bytes.data(), bytes.size()}; }

    [[nodiscard]] constexpr bool operator==(const ChunkId&) const = default;
    [[nodiscard]] constexpr auto operator<=>(const ChunkId&) const = default;
};

[[nodiscard]] constexpr ChunkId MakeChunkId(char a, char b, char c, char d)
{
    return ChunkId{{a, b, c, d}};
}

inline constexpr ChunkId kChunkRam = MakeChunkId('M', 'R', 'A', 'M');
inline constexpr ChunkId kChunkScratch = MakeChunkId('S', 'C', 'R', 'P');
inline constexpr ChunkId kChunkVram = MakeChunkId('V', 'R', 'A', 'M');
inline constexpr ChunkId kChunkGpu = MakeChunkId('G', 'P', 'U', 'S');
inline constexpr ChunkId kChunkSpu = MakeChunkId('S', 'P', 'U', 'S');
inline constexpr ChunkId kChunkCd = MakeChunkId('C', 'D', 'R', 'V');
inline constexpr ChunkId kChunkKernel = MakeChunkId('K', 'R', 'N', 'L');
inline constexpr ChunkId kChunkCoros = MakeChunkId('C', 'O', 'R', 'O');
inline constexpr ChunkId kChunkImages = MakeChunkId('I', 'M', 'G', 'S');
inline constexpr ChunkId kChunkMeta = MakeChunkId('M', 'E', 'T', 'A');
inline constexpr ChunkId kChunkResident = MakeChunkId('R', 'B', 'S', 'S');
inline constexpr ChunkId kChunkMemCard = MakeChunkId('M', 'C', 'R', 'D');
inline constexpr ChunkId kChunkSnd = MakeChunkId('S', 'N', 'D', 'S');
inline constexpr ChunkId kChunkLowRam = MakeChunkId('L', 'R', 'A', 'M');
inline constexpr ChunkId kChunkXa = MakeChunkId('X', 'A', 'D', 'E');
inline constexpr ChunkId kChunkGpuExt = MakeChunkId('G', 'E', 'X', 'T');

enum class SnapshotError : std::uint8_t
{
    Ok = 0,
    TruncatedHeader,
    BadMagic,
    UnsupportedVersion,
    TooManyChunks,
    OversizedChunk,
    TruncatedChunk,
    TrailingData,
    DuplicateChunk,
    NotAtBoundary,
    InvalidPayload,
};

[[nodiscard]] std::string_view SnapshotErrorString(SnapshotError error);

template <typename T>
    requires std::is_trivially_copyable_v<T>
[[nodiscard]] std::array<std::uint8_t, sizeof(T)> PodToBytes(const T& value) noexcept
{
    std::array<std::uint8_t, sizeof(T)> bytes{};
    core::MemoryCopy(bytes.data(), &value, sizeof(T));
    return bytes;
}

struct SnapshotHeader
{
    std::uint32_t format_version = kSnapshotFormatVersion;
    std::uint32_t flags = 0;
    std::uint64_t vsync_count = 0;
    std::uint32_t chunk_count = 0;
    std::uint32_t payload_crc32 = 0;
};

struct SnapshotChunkView
{
    ChunkId id{};
    std::uint32_t version = 0;
    std::span<const std::uint8_t> data;
};

struct SnapshotChunk
{
    ChunkId id{};
    std::uint32_t version = 1;
    std::vector<std::uint8_t> data;
};

class SnapshotWriter
{
public:
    explicit SnapshotWriter(std::uint64_t vsync_count = 0, std::uint32_t flags = 0);

    void AttachBuffer(std::span<std::uint8_t> storage) noexcept;
    void Reset(std::uint64_t vsync_count = 0, std::uint32_t flags = 0);

    [[nodiscard]] SnapshotError AddChunk(const ChunkId& id, std::span<const std::uint8_t> data,
                                         std::uint32_t chunk_version = 1);

    template <typename T>
        requires std::is_trivially_copyable_v<T>
    [[nodiscard]] SnapshotError AddPod(const ChunkId& id, const T& value,
                                       std::uint32_t chunk_version = 1)
    {
        return AddChunk(id, PodToBytes(value), chunk_version);
    }

    [[nodiscard]] std::uint32_t ChunkCount() const
    {
        return static_cast<std::uint32_t>(m_chunk_ids.size());
    }

    [[nodiscard]] std::vector<std::uint8_t> Finish() const;
    void FinishInto(std::vector<std::uint8_t>& out) const;
    [[nodiscard]] std::span<const std::uint8_t> FinishInPlace();

private:
    std::uint64_t m_vsync_count = 0;
    std::uint32_t m_flags = 0;
    std::vector<ChunkId> m_chunk_ids;
    std::vector<std::uint8_t> m_payload;
    std::span<std::uint8_t> m_ext_storage;
    std::size_t m_ext_used = 0U;
};

class SnapshotReader
{
public:
    [[nodiscard]] static SnapshotError Open(std::span<const std::uint8_t> bytes,
                                            SnapshotReader& out);

    [[nodiscard]] const SnapshotHeader& Header() const { return m_header; }

    [[nodiscard]] std::span<const SnapshotChunkView> Chunks() const { return m_chunks; }

    [[nodiscard]] std::optional<SnapshotChunkView> FindChunk(const ChunkId& id) const;

    template <typename T>
        requires std::is_trivially_copyable_v<T>
    [[nodiscard]] bool ReadPod(const ChunkId& id, T& out,
                               std::uint32_t* out_version = nullptr) const
    {
        const auto chunk = FindChunk(id);
        if (!chunk.has_value() || chunk->data.size() != sizeof(T))
        {
            return false;
        }
        core::MemoryCopy(&out, chunk->data.data(), sizeof(T));
        if (out_version != nullptr)
        {
            *out_version = chunk->version;
        }
        return true;
    }

private:
    SnapshotHeader m_header{};
    std::vector<SnapshotChunkView> m_chunks;
};

class SnapshotArchive
{
public:
    SnapshotArchive() = default;
    explicit SnapshotArchive(std::uint64_t vsync_count, std::uint32_t flags = 0);

    [[nodiscard]] SnapshotError AddChunk(const ChunkId& id, std::span<const std::uint8_t> data,
                                         std::uint32_t chunk_version = 1);

    template <typename T>
        requires std::is_trivially_copyable_v<T>
    [[nodiscard]] SnapshotError AddPod(const ChunkId& id, const T& value,
                                       std::uint32_t chunk_version = 1)
    {
        return AddChunk(id, PodToBytes(value), chunk_version);
    }

    [[nodiscard]] const SnapshotHeader& Header() const { return m_header; }

    [[nodiscard]] std::span<const SnapshotChunk> Chunks() const { return m_chunks; }

    [[nodiscard]] const SnapshotChunk* FindChunk(const ChunkId& id) const;

    [[nodiscard]] SnapshotError Serialize(std::vector<std::uint8_t>& out) const;
    [[nodiscard]] static SnapshotError Parse(std::span<const std::uint8_t> bytes,
                                             SnapshotArchive& out);

private:
    SnapshotHeader m_header{};
    std::vector<SnapshotChunk> m_chunks;
};

}
