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

namespace bof3 {

inline constexpr std::array<char, 8> kSnapshotMagic = {'B', 'O', 'F', '3', 'S', 'N', 'A', 'P'};
inline constexpr std::uint32_t kSnapshotFormatVersion = 1;
inline constexpr std::size_t kSnapshotHeaderSize = 32;
inline constexpr std::size_t kSnapshotChunkHeaderSize = 12;
inline constexpr std::size_t kMaxSnapshotChunkBytes = 64U * 1024U * 1024U;
inline constexpr std::uint32_t kMaxSnapshotChunkCount = 1024U;

struct ChunkId {
    std::array<char, 4> bytes{};

    [[nodiscard]] constexpr std::string_view View() const { return {bytes.data(), bytes.size()}; }

    [[nodiscard]] constexpr bool operator==(const ChunkId&) const = default;
    [[nodiscard]] constexpr auto operator<=>(const ChunkId&) const = default;
};

[[nodiscard]] constexpr ChunkId MakeChunkId(char a, char b, char c, char d) {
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

enum class SnapshotError : std::uint8_t {
    Ok = 0,
    TruncatedHeader,
    BadMagic,
    UnsupportedVersion,
    TooManyChunks,
    OversizedChunk,
    TruncatedChunk,
    TrailingData,
    DuplicateChunk,
    CrcMismatch,
};

[[nodiscard]] std::string_view SnapshotErrorString(SnapshotError error);

[[nodiscard]] std::uint32_t ComputeCrc32(std::span<const std::uint8_t> data);

struct SnapshotHeader {
    std::uint32_t format_version = kSnapshotFormatVersion;
    std::uint32_t flags = 0;
    std::uint64_t vsync_count = 0;
    std::uint32_t chunk_count = 0;
    std::uint32_t payload_crc32 = 0;
};

struct SnapshotChunkView {
    ChunkId id{};
    std::uint32_t version = 0;
    std::span<const std::uint8_t> data;
};

struct SnapshotChunk {
    ChunkId id{};
    std::uint32_t version = 1;
    std::vector<std::uint8_t> data;
};

class SnapshotWriter {
public:
    explicit SnapshotWriter(std::uint64_t vsync_count = 0, std::uint32_t flags = 0);

    [[nodiscard]] SnapshotError AddChunk(ChunkId id, std::span<const std::uint8_t> data,
                                         std::uint32_t chunk_version = 1);

    template <typename T>
        requires std::is_trivially_copyable_v<T>
    [[nodiscard]] SnapshotError AddPod(ChunkId id, const T& value,
                                       std::uint32_t chunk_version = 1) {
        std::array<std::uint8_t, sizeof(T)> bytes{};
        std::memcpy(bytes.data(), &value, sizeof(T));
        return AddChunk(id, bytes, chunk_version);
    }

    [[nodiscard]] std::uint32_t ChunkCount() const {
        return static_cast<std::uint32_t>(chunk_ids_.size());
    }

    [[nodiscard]] std::vector<std::uint8_t> Finish() const;

private:
    std::uint64_t vsync_count_ = 0;
    std::uint32_t flags_ = 0;
    std::vector<ChunkId> chunk_ids_;
    std::vector<std::uint8_t> payload_;
};

class SnapshotReader {
public:
    [[nodiscard]] static SnapshotError Open(std::span<const std::uint8_t> bytes,
                                            SnapshotReader& out);

    [[nodiscard]] const SnapshotHeader& Header() const { return header_; }

    [[nodiscard]] std::span<const SnapshotChunkView> Chunks() const { return chunks_; }

    [[nodiscard]] std::optional<SnapshotChunkView> FindChunk(ChunkId id) const;

    template <typename T>
        requires std::is_trivially_copyable_v<T>
    [[nodiscard]] bool ReadPod(ChunkId id, T& out, std::uint32_t* out_version = nullptr) const {
        const auto chunk = FindChunk(id);
        if (!chunk.has_value() || chunk->data.size() != sizeof(T)) {
            return false;
        }
        std::memcpy(&out, chunk->data.data(), sizeof(T));
        if (out_version != nullptr) {
            *out_version = chunk->version;
        }
        return true;
    }

private:
    SnapshotHeader header_{};
    std::vector<SnapshotChunkView> chunks_;
};

class SnapshotArchive {
public:
    SnapshotArchive() = default;
    explicit SnapshotArchive(std::uint64_t vsync_count, std::uint32_t flags = 0);

    [[nodiscard]] SnapshotError AddChunk(ChunkId id, std::span<const std::uint8_t> data,
                                         std::uint32_t chunk_version = 1);

    template <typename T>
        requires std::is_trivially_copyable_v<T>
    [[nodiscard]] SnapshotError AddPod(ChunkId id, const T& value,
                                       std::uint32_t chunk_version = 1) {
        std::array<std::uint8_t, sizeof(T)> bytes{};
        std::memcpy(bytes.data(), &value, sizeof(T));
        return AddChunk(id, bytes, chunk_version);
    }

    [[nodiscard]] const SnapshotHeader& Header() const { return header_; }

    [[nodiscard]] std::span<const SnapshotChunk> Chunks() const { return chunks_; }

    [[nodiscard]] const SnapshotChunk* FindChunk(ChunkId id) const;

    [[nodiscard]] SnapshotError Serialize(std::vector<std::uint8_t>& out) const;
    [[nodiscard]] static SnapshotError Parse(std::span<const std::uint8_t> bytes,
                                             SnapshotArchive& out);

private:
    SnapshotHeader header_{};
    std::vector<SnapshotChunk> chunks_;
};

[[nodiscard]] bool XorRleEncode(std::span<const std::uint8_t> base,
                                std::span<const std::uint8_t> target,
                                std::vector<std::uint8_t>& out_delta);

[[nodiscard]] bool XorRleDecode(std::span<const std::uint8_t> base,
                                std::span<const std::uint8_t> delta,
                                std::vector<std::uint8_t>& out_target);

[[nodiscard]] bool XorRleApplyInPlace(std::span<std::uint8_t> state,
                                      std::span<const std::uint8_t> delta);

struct RewindConfig {
    std::size_t max_memory_bytes = 64U * 1024U * 1024U;
    std::size_t keyframe_interval = 16U;
};

class RewindBuffer {
public:
    explicit RewindBuffer(RewindConfig config = {});

    bool Push(std::uint64_t vsync, std::span<const std::uint8_t> raw_bytes);

    [[nodiscard]] bool CanRewind() const { return frame_count_ > 0; }

    [[nodiscard]] bool Pop(std::uint64_t& out_vsync, std::vector<std::uint8_t>& out_bytes);

    [[nodiscard]] std::size_t Size() const { return frame_count_; }

    [[nodiscard]] std::size_t MemoryBytes() const { return stored_bytes_; }

    [[nodiscard]] std::size_t GopCount() const { return gops_.size(); }

    void Clear();

private:
    struct DeltaFrame {
        std::uint64_t vsync = 0;
        std::vector<std::uint8_t> delta;
    };

    struct Gop {
        std::uint64_t keyframe_vsync = 0;
        std::vector<std::uint8_t> keyframe;
        std::vector<DeltaFrame> deltas;
        std::size_t total_bytes = 0;
    };

    void EnsureLatest();
    [[nodiscard]] std::span<const std::uint8_t> CurrentTopBytes();
    void PushKeyframe(std::uint64_t vsync, std::span<const std::uint8_t> raw_bytes);
    void EvictToBudget(std::uint64_t latest_vsync, std::span<const std::uint8_t> latest_bytes);

    RewindConfig config_{};
    std::deque<Gop> gops_;
    std::vector<std::uint8_t> latest_;
    bool latest_valid_ = false;
    std::size_t frame_count_ = 0;
    std::size_t stored_bytes_ = 0;
};

}
