#pragma once

#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <deque>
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
inline constexpr std::size_t kDefaultRewindBytes = 32U * 1024U * 1024U;
inline constexpr std::size_t kDefaultKeyframeInterval = 16U;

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
    UnsafeState,
    InvalidPayload,
};

[[nodiscard]] std::string_view SnapshotErrorString(SnapshotError error);

template <typename T>
    requires std::is_trivially_copyable_v<T>
[[nodiscard]] std::array<std::uint8_t, sizeof(T)> PodToBytes(const T& value) noexcept
{
    std::array<std::uint8_t, sizeof(T)> bytes{};
    std::memcpy(bytes.data(), &value, sizeof(T));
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

private:
    std::uint64_t m_vsync_count = 0;
    std::uint32_t m_flags = 0;
    std::vector<ChunkId> m_chunk_ids;
    std::vector<std::uint8_t> m_payload;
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
        std::memcpy(&out, chunk->data.data(), sizeof(T));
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

[[nodiscard]] bool XorRleEncode(std::span<const std::uint8_t> base,
                                std::span<const std::uint8_t> target,
                                std::vector<std::uint8_t>& out_delta);

[[nodiscard]] bool XorRleDecode(std::span<const std::uint8_t> base,
                                std::span<const std::uint8_t> delta,
                                std::vector<std::uint8_t>& out_target);

[[nodiscard]] bool XorRleApplyInPlace(std::span<std::uint8_t> state,
                                      std::span<const std::uint8_t> delta);

class CLZ4DeltaCodec
{
public:
    CLZ4DeltaCodec();

    void Reserve(std::size_t raw_bytes);

    [[nodiscard]] bool Encode(std::span<const std::uint8_t> base,
                              std::span<const std::uint8_t> target,
                              std::vector<std::uint8_t>& out_delta);

    [[nodiscard]] bool Compress(std::span<const std::uint8_t> raw,
                                std::vector<std::uint8_t>& out_compressed);

    [[nodiscard]] static bool Decompress(std::span<const std::uint8_t> compressed,
                                         std::vector<std::uint8_t>& out_raw);

    [[nodiscard]] bool ApplyInPlace(std::span<std::uint8_t> state,
                                    std::span<const std::uint8_t> delta) const;

    [[nodiscard]] bool Decode(std::span<const std::uint8_t> base,
                              std::span<const std::uint8_t> delta,
                              std::vector<std::uint8_t>& out_target) const;

private:
    std::vector<std::uint64_t> m_lz4_state;
    mutable std::vector<std::uint8_t> m_xor_scratch;
    std::vector<std::uint8_t> m_compress_scratch;
};

struct RewindConfig
{
    std::size_t max_memory_bytes = kDefaultRewindBytes;
    std::size_t keyframe_interval = kDefaultKeyframeInterval;
};

class RewindBuffer
{
public:
    explicit RewindBuffer(RewindConfig config = {});

    bool Push(std::uint64_t vsync, std::span<const std::uint8_t> raw_bytes);

    [[nodiscard]] bool CanRewind() const { return m_frame_count > 0; }

    [[nodiscard]] bool Pop(std::uint64_t& out_vsync, std::vector<std::uint8_t>& out_bytes);

    [[nodiscard]] bool PeekAt(std::size_t index, std::uint64_t& out_vsync,
                              std::vector<std::uint8_t>& out_bytes) const;

    [[nodiscard]] std::optional<std::uint64_t> VSyncAt(std::size_t index) const;

    void TruncateTo(std::size_t keep_count);

    [[nodiscard]] std::size_t Size() const { return m_frame_count; }

    [[nodiscard]] std::size_t MemoryBytes() const { return m_stored_bytes; }

    [[nodiscard]] std::size_t GopCount() const { return m_gops.size(); }

    void Clear();

private:
    struct DeltaFrame
    {
        std::uint64_t vsync = 0;
        std::vector<std::uint8_t> delta;
    };

    struct Gop
    {
        std::uint64_t keyframe_vsync = 0;
        std::size_t keyframe_raw_size = 0;
        bool keyframe_compressed = false;
        std::vector<std::uint8_t> keyframe;
        std::vector<DeltaFrame> deltas;
        std::size_t total_bytes = 0;
    };

    void PushKeyframe(std::uint64_t vsync, std::span<const std::uint8_t> raw_bytes);
    void EvictToBudget(std::uint64_t latest_vsync, std::span<const std::uint8_t> latest_bytes);
    [[nodiscard]] static bool DecodeKeyframe(const Gop& gop, std::vector<std::uint8_t>& out_bytes);

    RewindConfig m_config{};
    CLZ4DeltaCodec m_codec;
    std::deque<Gop> m_gops;
    std::vector<std::uint8_t> m_active_keyframe;
    std::size_t m_frame_count = 0;
    std::size_t m_stored_bytes = 0;
};

}
