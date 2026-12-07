#include "core/snapshot.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace bof3 {
namespace {
constexpr std::size_t kMaxSnapshotPayloadBytes = 256U * 1024U * 1024U;
constexpr std::uint32_t kCrc32Poly = 0xEDB88320U;
constexpr std::uint32_t kCrc32Init = 0xFFFFFFFFU;

constexpr std::uint8_t kZeroExtTag = 0x7FU;
constexpr std::uint8_t kLiteralFlag = 0x80U;
constexpr std::uint8_t kLiteralExtTag = 0xFFU;
constexpr std::size_t kMaxShortRun = 127U;
constexpr std::size_t kMinZeroRunBreak = 6U;

constexpr std::array<std::uint32_t, 256> BuildCrc32Table() {
    std::array<std::uint32_t, 256> table{};
    for (std::uint32_t i = 0; i < 256U; ++i) {
        std::uint32_t crc = i;
        for (int bit = 0; bit < 8; ++bit) {
            if ((crc & 1U) != 0U) {
                crc = (crc >> 1U) ^ kCrc32Poly;
            } else {
                crc >>= 1U;
            }
        }
        table[i] = crc;
    }
    return table;
}

constexpr std::array<std::uint32_t, 256> kCrc32Table = BuildCrc32Table();

void AppendLe32(std::vector<std::uint8_t>& out, std::uint32_t value) {
    out.push_back(static_cast<std::uint8_t>(value & 0xFFU));
    out.push_back(static_cast<std::uint8_t>((value >> 8U) & 0xFFU));
    out.push_back(static_cast<std::uint8_t>((value >> 16U) & 0xFFU));
    out.push_back(static_cast<std::uint8_t>((value >> 24U) & 0xFFU));
}

void AppendLe64(std::vector<std::uint8_t>& out, std::uint64_t value) {
    AppendLe32(out, static_cast<std::uint32_t>(value & 0xFFFFFFFFULL));
    AppendLe32(out, static_cast<std::uint32_t>((value >> 32U) & 0xFFFFFFFFULL));
}

std::uint32_t ReadLe32(std::span<const std::uint8_t> bytes, std::size_t offset) {
    return static_cast<std::uint32_t>(bytes[offset]) |
           (static_cast<std::uint32_t>(bytes[offset + 1]) << 8U) |
           (static_cast<std::uint32_t>(bytes[offset + 2]) << 16U) |
           (static_cast<std::uint32_t>(bytes[offset + 3]) << 24U);
}

std::uint64_t ReadLe64(std::span<const std::uint8_t> bytes, std::size_t offset) {
    const std::uint64_t lo = ReadLe32(bytes, offset);
    const std::uint64_t hi = ReadLe32(bytes, offset + 4);
    return lo | (hi << 32U);
}

bool HasChunkId(std::span<const ChunkId> ids, ChunkId target) {
    return std::ranges::find(ids, target) != ids.end();
}

bool HasChunkViewId(std::span<const SnapshotChunkView> chunks, ChunkId target) {
    return std::ranges::any_of(
        chunks, [target](const SnapshotChunkView& chunk) { return chunk.id == target; });
}

SnapshotError ParseHeader(std::span<const std::uint8_t> bytes, SnapshotHeader& out) {
    if (bytes.size() < kSnapshotHeaderSize) {
        return SnapshotError::TruncatedHeader;
    }
    if (std::memcmp(bytes.data(), kSnapshotMagic.data(), kSnapshotMagic.size()) != 0) {
        return SnapshotError::BadMagic;
    }
    out.format_version = ReadLe32(bytes, 8);
    if (out.format_version != kSnapshotFormatVersion) {
        return SnapshotError::UnsupportedVersion;
    }
    out.flags = ReadLe32(bytes, 12);
    out.vsync_count = ReadLe64(bytes, 16);
    out.chunk_count = ReadLe32(bytes, 24);
    out.payload_crc32 = ReadLe32(bytes, 28);
    if (out.chunk_count > kMaxSnapshotChunkCount) {
        return SnapshotError::TooManyChunks;
    }
    return SnapshotError::Ok;
}

SnapshotError ParseNextChunk(std::span<const std::uint8_t> payload, std::size_t& offset,
                             std::vector<SnapshotChunkView>& chunks) {
    if (payload.size() - offset < kSnapshotChunkHeaderSize) {
        return SnapshotError::TruncatedChunk;
    }
    ChunkId id{};
    std::memcpy(id.bytes.data(), payload.data() + offset, id.bytes.size());
    const std::uint32_t byte_size = ReadLe32(payload, offset + 4);
    const std::uint32_t chunk_version = ReadLe32(payload, offset + 8);
    offset += kSnapshotChunkHeaderSize;

    if (byte_size > kMaxSnapshotChunkBytes) {
        return SnapshotError::OversizedChunk;
    }
    if (byte_size > payload.size() - offset) {
        return SnapshotError::TruncatedChunk;
    }
    if (HasChunkViewId(chunks, id)) {
        return SnapshotError::DuplicateChunk;
    }
    chunks.push_back(SnapshotChunkView{
        .id = id,
        .version = chunk_version,
        .data = payload.subspan(offset, byte_size),
    });
    offset += byte_size;
    return SnapshotError::Ok;
}

std::size_t CountZeroXorRun(std::span<const std::uint8_t> base,
                            std::span<const std::uint8_t> target, std::size_t start) {
    const std::size_t total = base.size();
    std::size_t pos = start;
    while (pos + sizeof(std::uint64_t) <= total) {
        std::uint64_t lhs = 0;
        std::uint64_t rhs = 0;
        std::memcpy(&lhs, base.data() + pos, sizeof(lhs));
        std::memcpy(&rhs, target.data() + pos, sizeof(rhs));
        if (lhs != rhs) {
            break;
        }
        pos += sizeof(std::uint64_t);
    }
    while (pos < total && base[pos] == target[pos]) {
        ++pos;
    }
    return pos - start;
}

std::size_t FindNextZeroRun(std::span<const std::uint8_t> base,
                            std::span<const std::uint8_t> target, std::size_t start) {
    const std::size_t total = base.size();
    std::size_t pos = start;
    std::size_t zero_streak = 0;
    while (pos < total) {
        if (base[pos] == target[pos]) {
            ++zero_streak;
            if (zero_streak >= kMinZeroRunBreak) {
                return pos + 1 - zero_streak;
            }
        } else {
            zero_streak = 0;
        }
        ++pos;
    }
    return total;
}

void EmitZeroRun(std::vector<std::uint8_t>& out, std::size_t count) {
    if (count <= kMaxShortRun) {
        out.push_back(static_cast<std::uint8_t>(count - 1U));
        return;
    }
    out.push_back(kZeroExtTag);
    AppendLe32(out, static_cast<std::uint32_t>(count));
}

void EmitLiteralRun(std::vector<std::uint8_t>& out, std::span<const std::uint8_t> base,
                    std::span<const std::uint8_t> target, std::size_t start, std::size_t count) {
    if (count <= kMaxShortRun) {
        out.push_back(static_cast<std::uint8_t>(kLiteralFlag | (count - 1U)));
    } else {
        out.push_back(kLiteralExtTag);
        AppendLe32(out, static_cast<std::uint32_t>(count));
    }
    const std::size_t old_size = out.size();
    out.resize(old_size + count);
    for (std::size_t i = 0; i < count; ++i) {
        out[old_size + i] = static_cast<std::uint8_t>(base[start + i] ^ target[start + i]);
    }
}

bool DecodeRunCount(std::span<const std::uint8_t> delta, std::size_t& delta_pos,
                    std::uint8_t low_bits, std::size_t& out_count) {
    if (low_bits != kZeroExtTag) {
        out_count = static_cast<std::size_t>(low_bits) + 1U;
        return true;
    }
    if (delta.size() - delta_pos < sizeof(std::uint32_t)) {
        return false;
    }
    const std::uint32_t extended = ReadLe32(delta, delta_pos);
    delta_pos += sizeof(std::uint32_t);
    if (extended == 0U) {
        return false;
    }
    out_count = static_cast<std::size_t>(extended);
    return true;
}

}

std::string_view SnapshotErrorString(SnapshotError error) {
    switch (error) {
        case SnapshotError::Ok:
            return "ok";
        case SnapshotError::TruncatedHeader:
            return "snapshot truncated before end of header";
        case SnapshotError::BadMagic:
            return "snapshot header magic mismatch";
        case SnapshotError::UnsupportedVersion:
            return "unsupported snapshot format version";
        case SnapshotError::TooManyChunks:
            return "snapshot chunk count exceeds maximum limit";
        case SnapshotError::OversizedChunk:
            return "snapshot chunk size exceeds maximum limit";
        case SnapshotError::TruncatedChunk:
            return "snapshot truncated inside chunk";
        case SnapshotError::TrailingData:
            return "unexpected trailing bytes after final chunk";
        case SnapshotError::DuplicateChunk:
            return "duplicate snapshot chunk id";
        case SnapshotError::CrcMismatch:
            return "snapshot payload CRC32 mismatch";
    }
    return "unknown snapshot error";
}

std::uint32_t ComputeCrc32(std::span<const std::uint8_t> data) {
    std::uint32_t crc = kCrc32Init;
    for (const std::uint8_t byte : data) {
        crc = kCrc32Table[(crc ^ byte) & 0xFFU] ^ (crc >> 8U);
    }
    return crc ^ kCrc32Init;
}

SnapshotWriter::SnapshotWriter(std::uint64_t vsync_count, std::uint32_t flags)
    : vsync_count_(vsync_count), flags_(flags) {}

SnapshotError SnapshotWriter::AddChunk(ChunkId id, std::span<const std::uint8_t> data,
                                       std::uint32_t chunk_version) {
    if (chunk_ids_.size() >= kMaxSnapshotChunkCount) {
        return SnapshotError::TooManyChunks;
    }
    if (HasChunkId(chunk_ids_, id)) {
        return SnapshotError::DuplicateChunk;
    }
    if (data.size() > kMaxSnapshotChunkBytes) {
        return SnapshotError::OversizedChunk;
    }
    const std::size_t record_bytes = kSnapshotChunkHeaderSize + data.size();
    if (record_bytes > kMaxSnapshotPayloadBytes - payload_.size()) {
        return SnapshotError::OversizedChunk;
    }

    chunk_ids_.push_back(id);
    payload_.reserve(payload_.size() + record_bytes);
    for (const char ch : id.bytes) {
        payload_.push_back(static_cast<std::uint8_t>(ch));
    }
    AppendLe32(payload_, static_cast<std::uint32_t>(data.size()));
    AppendLe32(payload_, chunk_version);
    payload_.insert(payload_.end(), data.begin(), data.end());
    return SnapshotError::Ok;
}

std::vector<std::uint8_t> SnapshotWriter::Finish() const {
    std::vector<std::uint8_t> out;
    out.reserve(kSnapshotHeaderSize + payload_.size());
    for (const char ch : kSnapshotMagic) {
        out.push_back(static_cast<std::uint8_t>(ch));
    }
    AppendLe32(out, kSnapshotFormatVersion);
    AppendLe32(out, flags_);
    AppendLe64(out, vsync_count_);
    AppendLe32(out, static_cast<std::uint32_t>(chunk_ids_.size()));
    AppendLe32(out, ComputeCrc32(payload_));
    out.insert(out.end(), payload_.begin(), payload_.end());
    return out;
}

SnapshotError SnapshotReader::Open(std::span<const std::uint8_t> bytes, SnapshotReader& out) {
    out = SnapshotReader{};

    SnapshotHeader header{};
    if (const SnapshotError err = ParseHeader(bytes, header); err != SnapshotError::Ok) {
        return err;
    }

    const auto payload = bytes.subspan(kSnapshotHeaderSize);
    if (header.chunk_count > payload.size() / kSnapshotChunkHeaderSize) {
        return SnapshotError::TruncatedChunk;
    }

    std::vector<SnapshotChunkView> chunks;
    chunks.reserve(header.chunk_count);
    std::size_t offset = 0;
    for (std::uint32_t i = 0; i < header.chunk_count; ++i) {
        if (const SnapshotError err = ParseNextChunk(payload, offset, chunks);
            err != SnapshotError::Ok) {
            return err;
        }
    }
    if (offset != payload.size()) {
        return SnapshotError::TrailingData;
    }
    if (ComputeCrc32(payload) != header.payload_crc32) {
        return SnapshotError::CrcMismatch;
    }

    out.header_ = header;
    out.chunks_ = std::move(chunks);
    return SnapshotError::Ok;
}

std::optional<SnapshotChunkView> SnapshotReader::FindChunk(ChunkId id) const {
    for (const SnapshotChunkView& chunk : chunks_) {
        if (chunk.id == id) {
            return chunk;
        }
    }
    return std::nullopt;
}

SnapshotArchive::SnapshotArchive(std::uint64_t vsync_count, std::uint32_t flags) {
    header_.vsync_count = vsync_count;
    header_.flags = flags;
}

SnapshotError SnapshotArchive::AddChunk(ChunkId id, std::span<const std::uint8_t> data,
                                        std::uint32_t chunk_version) {
    if (chunks_.size() >= kMaxSnapshotChunkCount) {
        return SnapshotError::TooManyChunks;
    }
    if (FindChunk(id) != nullptr) {
        return SnapshotError::DuplicateChunk;
    }
    if (data.size() > kMaxSnapshotChunkBytes) {
        return SnapshotError::OversizedChunk;
    }
    chunks_.push_back(SnapshotChunk{
        .id = id,
        .version = chunk_version,
        .data = {data.begin(), data.end()},
    });
    header_.chunk_count = static_cast<std::uint32_t>(chunks_.size());
    return SnapshotError::Ok;
}

const SnapshotChunk* SnapshotArchive::FindChunk(ChunkId id) const {
    for (const SnapshotChunk& chunk : chunks_) {
        if (chunk.id == id) {
            return &chunk;
        }
    }
    return nullptr;
}

SnapshotError SnapshotArchive::Serialize(std::vector<std::uint8_t>& out) const {
    out.clear();
    SnapshotWriter writer(header_.vsync_count, header_.flags);
    for (const SnapshotChunk& chunk : chunks_) {
        if (const SnapshotError err = writer.AddChunk(chunk.id, chunk.data, chunk.version);
            err != SnapshotError::Ok) {
            return err;
        }
    }
    out = writer.Finish();
    return SnapshotError::Ok;
}

SnapshotError SnapshotArchive::Parse(std::span<const std::uint8_t> bytes, SnapshotArchive& out) {
    out = SnapshotArchive{};
    SnapshotReader reader;
    if (const SnapshotError err = SnapshotReader::Open(bytes, reader); err != SnapshotError::Ok) {
        return err;
    }
    out.header_ = reader.Header();
    out.chunks_.reserve(reader.Chunks().size());
    for (const SnapshotChunkView& view : reader.Chunks()) {
        out.chunks_.push_back(SnapshotChunk{
            .id = view.id,
            .version = view.version,
            .data = {view.data.begin(), view.data.end()},
        });
    }
    return SnapshotError::Ok;
}

bool XorRleEncode(std::span<const std::uint8_t> base, std::span<const std::uint8_t> target,
                  std::vector<std::uint8_t>& out_delta) {
    out_delta.clear();
    if (base.size() != target.size()) {
        return false;
    }
    if constexpr (sizeof(std::size_t) > sizeof(std::uint32_t)) {
        if (base.size() > std::numeric_limits<std::uint32_t>::max()) {
            return false;
        }
    }

    const std::size_t total = base.size();
    std::size_t pos = 0;
    while (pos < total) {
        if (base[pos] == target[pos]) {
            const std::size_t zeros = CountZeroXorRun(base, target, pos);
            EmitZeroRun(out_delta, zeros);
            pos += zeros;
        } else {
            const std::size_t end = FindNextZeroRun(base, target, pos);
            EmitLiteralRun(out_delta, base, target, pos, end - pos);
            pos = end;
        }
    }
    return true;
}

bool XorRleApplyInPlace(std::span<std::uint8_t> state, std::span<const std::uint8_t> delta) {
    std::size_t state_pos = 0;
    std::size_t delta_pos = 0;
    while (delta_pos < delta.size()) {
        const std::uint8_t tag = delta[delta_pos++];
        const bool is_literal = (tag & kLiteralFlag) != 0U;
        std::size_t count = 0;
        if (!DecodeRunCount(delta, delta_pos, static_cast<std::uint8_t>(tag & kZeroExtTag),
                            count)) {
            return false;
        }
        if (count > state.size() - state_pos) {
            return false;
        }
        if (is_literal) {
            if (count > delta.size() - delta_pos) {
                return false;
            }
            for (std::size_t i = 0; i < count; ++i) {
                state[state_pos + i] ^= delta[delta_pos + i];
            }
            delta_pos += count;
        }
        state_pos += count;
    }
    return state_pos == state.size();
}

bool XorRleDecode(std::span<const std::uint8_t> base, std::span<const std::uint8_t> delta,
                  std::vector<std::uint8_t>& out_target) {
    out_target.assign(base.begin(), base.end());
    if (!XorRleApplyInPlace(out_target, delta)) {
        out_target.clear();
        return false;
    }
    return true;
}

RewindBuffer::RewindBuffer(RewindConfig config) : config_(config) {
    if (config_.keyframe_interval == 0U) {
        config_.keyframe_interval = 1U;
    }
}

void RewindBuffer::Clear() {
    gops_.clear();
    latest_.clear();
    latest_valid_ = false;
    frame_count_ = 0;
    stored_bytes_ = 0;
}

void RewindBuffer::EnsureLatest() {
    if (latest_valid_ || gops_.empty() || gops_.back().deltas.empty()) {
        return;
    }
    const Gop& top = gops_.back();
    latest_ = top.keyframe;
    for (const DeltaFrame& entry : top.deltas) {
        (void)XorRleApplyInPlace(latest_, entry.delta);
    }
    latest_valid_ = true;
}

std::span<const std::uint8_t> RewindBuffer::CurrentTopBytes() {
    if (gops_.back().deltas.empty()) {
        return gops_.back().keyframe;
    }
    EnsureLatest();
    return latest_;
}

void RewindBuffer::PushKeyframe(std::uint64_t vsync, std::span<const std::uint8_t> raw_bytes) {
    Gop gop;
    gop.keyframe_vsync = vsync;
    gop.keyframe.assign(raw_bytes.begin(), raw_bytes.end());
    gop.total_bytes = raw_bytes.size();
    stored_bytes_ += gop.total_bytes;
    ++frame_count_;
    gops_.push_back(std::move(gop));
    latest_.clear();
    latest_valid_ = false;
}

void RewindBuffer::EvictToBudget(std::uint64_t latest_vsync,
                                 std::span<const std::uint8_t> latest_bytes) {
    while (gops_.size() > 1U && stored_bytes_ > config_.max_memory_bytes) {
        const Gop& oldest = gops_.front();
        stored_bytes_ -= oldest.total_bytes;
        frame_count_ -= 1U + oldest.deltas.size();
        gops_.pop_front();
    }
    if (stored_bytes_ > config_.max_memory_bytes) {
        Clear();
        PushKeyframe(latest_vsync, latest_bytes);
    }
}

bool RewindBuffer::Push(std::uint64_t vsync, std::span<const std::uint8_t> raw_bytes) {
    if (raw_bytes.size() > config_.max_memory_bytes) {
        return false;
    }
    const bool can_delta = !gops_.empty() &&
                           (1U + gops_.back().deltas.size() < config_.keyframe_interval) &&
                           (raw_bytes.size() == gops_.back().keyframe.size());
    if (can_delta) {
        std::vector<std::uint8_t> delta;
        if (XorRleEncode(CurrentTopBytes(), raw_bytes, delta) && delta.size() <= raw_bytes.size()) {
            const std::size_t delta_bytes = delta.size();
            gops_.back().deltas.push_back(DeltaFrame{.vsync = vsync, .delta = std::move(delta)});
            gops_.back().total_bytes += delta_bytes;
            stored_bytes_ += delta_bytes;
            ++frame_count_;
            latest_.assign(raw_bytes.begin(), raw_bytes.end());
            latest_valid_ = true;
            EvictToBudget(vsync, raw_bytes);
            return true;
        }
    }
    PushKeyframe(vsync, raw_bytes);
    EvictToBudget(vsync, raw_bytes);
    return true;
}

bool RewindBuffer::Pop(std::uint64_t& out_vsync, std::vector<std::uint8_t>& out_bytes) {
    if (gops_.empty()) {
        return false;
    }
    Gop& top = gops_.back();
    if (top.deltas.empty()) {
        out_vsync = top.keyframe_vsync;
        out_bytes = std::move(top.keyframe);
        stored_bytes_ -= top.total_bytes;
        --frame_count_;
        gops_.pop_back();
        latest_.clear();
        latest_valid_ = false;
        return true;
    }

    EnsureLatest();
    const DeltaFrame popped = std::move(top.deltas.back());
    top.deltas.pop_back();
    out_vsync = popped.vsync;
    out_bytes = latest_;
    top.total_bytes -= popped.delta.size();
    stored_bytes_ -= popped.delta.size();
    --frame_count_;
    if (top.deltas.empty()) {
        latest_.clear();
        latest_valid_ = false;
    } else {
        (void)XorRleApplyInPlace(latest_, popped.delta);
    }
    return true;
}

}
