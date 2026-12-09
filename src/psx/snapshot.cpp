#include "psx/snapshot.h"

#include "core/endian.h"
#include <lz4.h>

#include <algorithm>
#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace psx
{
namespace
{
constexpr std::size_t kMaxSnapshotPayloadBytes = std::size_t{256U} * 1024U * 1024U;

constexpr std::size_t kHeaderVersionOffset = 8;
constexpr std::size_t kHeaderFlagsOffset = 12;
constexpr std::size_t kHeaderVsyncOffset = 16;
constexpr std::size_t kHeaderChunkCountOffset = 24;
constexpr std::size_t kHeaderCrcOffset = 28;
constexpr std::size_t kChunkSizeOffset = 4;
constexpr std::size_t kChunkVersionOffset = 8;

constexpr std::uint8_t kZeroExtTag = 0x7FU;
constexpr std::uint8_t kLiteralFlag = 0x80U;
constexpr std::uint8_t kLiteralExtTag = 0xFFU;
constexpr std::size_t kMaxShortRun = 127U;
constexpr std::size_t kMinZeroRunBreak = 6U;

struct RleRun
{
    bool literal = false;
    std::size_t count = 0;
};

template <std::unsigned_integral T> void AppendLe(std::vector<std::uint8_t>& out, T value)
{
    std::array<std::uint8_t, sizeof(T)> bytes{};
    core::WriteInt<T, false>(bytes.data(), value);
    out.insert(out.end(), bytes.begin(), bytes.end());
}

bool HasChunkId(std::span<const ChunkId> ids, const ChunkId& target)
{
    return std::ranges::find(ids, target) != ids.end();
}

bool HasChunkViewId(std::span<const SnapshotChunkView> chunks, const ChunkId& target)
{
    return std::ranges::any_of(chunks, [&target](const SnapshotChunkView& chunk)
                               { return chunk.id == target; });
}

SnapshotError ParseHeader(std::span<const std::uint8_t> bytes, SnapshotHeader& out)
{
    if (bytes.size() < kSnapshotHeaderSize)
    {
        return SnapshotError::TruncatedHeader;
    }
    if (std::memcmp(bytes.data(), kSnapshotMagic.data(), kSnapshotMagic.size()) != 0)
    {
        return SnapshotError::BadMagic;
    }
    out.format_version = core::ReadLe32(bytes.data() + kHeaderVersionOffset);
    if (out.format_version != kSnapshotFormatVersion)
    {
        return SnapshotError::UnsupportedVersion;
    }
    out.flags = core::ReadLe32(bytes.data() + kHeaderFlagsOffset);
    out.vsync_count = core::ReadLe64(bytes.data() + kHeaderVsyncOffset);
    out.chunk_count = core::ReadLe32(bytes.data() + kHeaderChunkCountOffset);
    out.payload_crc32 = core::ReadLe32(bytes.data() + kHeaderCrcOffset);
    if (out.chunk_count > kMaxSnapshotChunkCount)
    {
        return SnapshotError::TooManyChunks;
    }
    return SnapshotError::Ok;
}

SnapshotError ParseNextChunk(std::span<const std::uint8_t> payload, std::size_t& offset,
                             std::vector<SnapshotChunkView>& chunks)
{
    if (payload.size() - offset < kSnapshotChunkHeaderSize)
    {
        return SnapshotError::TruncatedChunk;
    }
    ChunkId id{};
    std::memcpy(id.bytes.data(), payload.data() + offset, id.bytes.size());
    const std::uint32_t byte_size = core::ReadLe32(payload.data() + offset + kChunkSizeOffset);
    const std::uint32_t chunk_version =
        core::ReadLe32(payload.data() + offset + kChunkVersionOffset);
    offset += kSnapshotChunkHeaderSize;

    if (byte_size > kMaxSnapshotChunkBytes)
    {
        return SnapshotError::OversizedChunk;
    }
    if (byte_size > payload.size() - offset)
    {
        return SnapshotError::TruncatedChunk;
    }
    if (HasChunkViewId(chunks, id))
    {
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
                            std::span<const std::uint8_t> target, std::size_t start)
{
    const std::size_t total = base.size();
    std::size_t pos = start;
    while (pos + sizeof(std::uint64_t) <= total)
    {
        std::uint64_t lhs = 0;
        std::uint64_t rhs = 0;
        std::memcpy(&lhs, base.data() + pos, sizeof(lhs));
        std::memcpy(&rhs, target.data() + pos, sizeof(rhs));
        if (lhs != rhs)
        {
            break;
        }
        pos += sizeof(std::uint64_t);
    }
    while (pos < total && base[pos] == target[pos])
    {
        ++pos;
    }
    return pos - start;
}

std::size_t FindNextZeroRun(std::span<const std::uint8_t> base,
                            std::span<const std::uint8_t> target, std::size_t start)
{
    const std::size_t total = base.size();
    std::size_t pos = start;
    std::size_t zero_streak = 0;
    while (pos < total)
    {
        if (base[pos] == target[pos])
        {
            ++zero_streak;
            if (zero_streak >= kMinZeroRunBreak)
            {
                return pos + 1 - zero_streak;
            }
        }
        else
        {
            zero_streak = 0;
        }
        ++pos;
    }
    return total;
}

void EmitZeroRun(std::vector<std::uint8_t>& out, std::size_t count)
{
    if (count <= kMaxShortRun)
    {
        out.push_back(static_cast<std::uint8_t>(count - 1U));
        return;
    }
    out.push_back(kZeroExtTag);
    AppendLe<std::uint32_t>(out, static_cast<std::uint32_t>(count));
}

void EmitLiteralRun(std::vector<std::uint8_t>& out, std::span<const std::uint8_t> base,
                    std::span<const std::uint8_t> target, std::size_t start, std::size_t count)
{
    if (count <= kMaxShortRun)
    {
        out.push_back(static_cast<std::uint8_t>(kLiteralFlag | (count - 1U)));
    }
    else
    {
        out.push_back(kLiteralExtTag);
        AppendLe<std::uint32_t>(out, static_cast<std::uint32_t>(count));
    }
    const std::size_t old_size = out.size();
    out.resize(old_size + count);
    for (std::size_t i = 0; i < count; ++i)
    {
        out[old_size + i] = static_cast<std::uint8_t>(base[start + i] ^ target[start + i]);
    }
}

std::optional<RleRun> DecodeNextRun(std::span<const std::uint8_t> delta, std::size_t& delta_pos)
{
    const std::uint8_t tag = delta[delta_pos++];
    const bool literal = (tag & kLiteralFlag) != 0U;
    const auto low_bits = static_cast<std::uint8_t>(tag & kZeroExtTag);
    if (low_bits != kZeroExtTag)
    {
        return RleRun{.literal = literal, .count = static_cast<std::size_t>(low_bits) + 1U};
    }
    const auto extended = core::TryReadLe32(delta, delta_pos);
    if (!extended || *extended == 0U)
    {
        return std::nullopt;
    }
    delta_pos += sizeof(std::uint32_t);
    return RleRun{.literal = literal, .count = static_cast<std::size_t>(*extended)};
}

}

std::string_view SnapshotErrorString(SnapshotError error)
{
    switch (error)
    {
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
    case SnapshotError::UnsafeState:
        return "cannot capture or restore snapshot while an exec program, overlay transfer, or "
               "worker thread is active";
    case SnapshotError::InvalidPayload:
        return "snapshot chunk payload is missing, malformed, or incompatible";
    }
    return "unknown snapshot error";
}

SnapshotWriter::SnapshotWriter(std::uint64_t vsync_count, std::uint32_t flags)
    : m_vsync_count(vsync_count), m_flags(flags)
{
}

void SnapshotWriter::Reset(std::uint64_t vsync_count, std::uint32_t flags)
{
    m_vsync_count = vsync_count;
    m_flags = flags;
    m_chunk_ids.clear();
    m_payload.clear();
}

SnapshotError SnapshotWriter::AddChunk(const ChunkId& id, std::span<const std::uint8_t> data,
                                       std::uint32_t chunk_version)
{
    if (m_chunk_ids.size() >= kMaxSnapshotChunkCount)
    {
        return SnapshotError::TooManyChunks;
    }
    if (HasChunkId(m_chunk_ids, id))
    {
        return SnapshotError::DuplicateChunk;
    }
    if (data.size() > kMaxSnapshotChunkBytes)
    {
        return SnapshotError::OversizedChunk;
    }
    const std::size_t record_bytes = kSnapshotChunkHeaderSize + data.size();
    if (record_bytes > kMaxSnapshotPayloadBytes - m_payload.size())
    {
        return SnapshotError::OversizedChunk;
    }

    m_chunk_ids.push_back(id);
    m_payload.reserve(m_payload.size() + record_bytes);
    for (const char ch : id.bytes)
    {
        m_payload.push_back(static_cast<std::uint8_t>(ch));
    }
    AppendLe<std::uint32_t>(m_payload, static_cast<std::uint32_t>(data.size()));
    AppendLe<std::uint32_t>(m_payload, chunk_version);
    m_payload.insert(m_payload.end(), data.begin(), data.end());
    return SnapshotError::Ok;
}

void SnapshotWriter::FinishInto(std::vector<std::uint8_t>& out) const
{
    out.clear();
    out.reserve(kSnapshotHeaderSize + m_payload.size());
    for (const char ch : kSnapshotMagic)
    {
        out.push_back(static_cast<std::uint8_t>(ch));
    }
    AppendLe<std::uint32_t>(out, kSnapshotFormatVersion);
    AppendLe<std::uint32_t>(out, m_flags);
    AppendLe<std::uint64_t>(out, m_vsync_count);
    AppendLe<std::uint32_t>(out, static_cast<std::uint32_t>(m_chunk_ids.size()));
    AppendLe<std::uint32_t>(out, 0U);
    out.insert(out.end(), m_payload.begin(), m_payload.end());
}

std::vector<std::uint8_t> SnapshotWriter::Finish() const
{
    std::vector<std::uint8_t> out;
    FinishInto(out);
    return out;
}

SnapshotError SnapshotReader::Open(std::span<const std::uint8_t> bytes, SnapshotReader& out)
{
    out = SnapshotReader{};

    SnapshotHeader header{};
    if (const SnapshotError err = ParseHeader(bytes, header); err != SnapshotError::Ok)
    {
        return err;
    }

    const auto payload = bytes.subspan(kSnapshotHeaderSize);
    if (header.chunk_count > payload.size() / kSnapshotChunkHeaderSize)
    {
        return SnapshotError::TruncatedChunk;
    }

    std::vector<SnapshotChunkView> chunks;
    chunks.reserve(header.chunk_count);
    std::size_t offset = 0;
    for (std::uint32_t i = 0; i < header.chunk_count; ++i)
    {
        if (const SnapshotError err = ParseNextChunk(payload, offset, chunks);
            err != SnapshotError::Ok)
        {
            return err;
        }
    }
    if (offset != payload.size())
    {
        return SnapshotError::TrailingData;
    }

    out.m_header = header;
    out.m_chunks = std::move(chunks);
    return SnapshotError::Ok;
}

std::optional<SnapshotChunkView> SnapshotReader::FindChunk(const ChunkId& id) const
{
    for (const SnapshotChunkView& chunk : m_chunks)
    {
        if (chunk.id == id)
        {
            return chunk;
        }
    }
    return std::nullopt;
}

SnapshotArchive::SnapshotArchive(std::uint64_t vsync_count, std::uint32_t flags)
{
    m_header.vsync_count = vsync_count;
    m_header.flags = flags;
}

SnapshotError SnapshotArchive::AddChunk(const ChunkId& id, std::span<const std::uint8_t> data,
                                        std::uint32_t chunk_version)
{
    if (m_chunks.size() >= kMaxSnapshotChunkCount)
    {
        return SnapshotError::TooManyChunks;
    }
    if (FindChunk(id) != nullptr)
    {
        return SnapshotError::DuplicateChunk;
    }
    if (data.size() > kMaxSnapshotChunkBytes)
    {
        return SnapshotError::OversizedChunk;
    }
    m_chunks.push_back(SnapshotChunk{
        .id = id,
        .version = chunk_version,
        .data = {data.begin(), data.end()},
    });
    m_header.chunk_count = static_cast<std::uint32_t>(m_chunks.size());
    return SnapshotError::Ok;
}

const SnapshotChunk* SnapshotArchive::FindChunk(const ChunkId& id) const
{
    for (const SnapshotChunk& chunk : m_chunks)
    {
        if (chunk.id == id)
        {
            return &chunk;
        }
    }
    return nullptr;
}

SnapshotError SnapshotArchive::Serialize(std::vector<std::uint8_t>& out) const
{
    out.clear();
    SnapshotWriter writer(m_header.vsync_count, m_header.flags);
    for (const SnapshotChunk& chunk : m_chunks)
    {
        if (const SnapshotError err = writer.AddChunk(chunk.id, chunk.data, chunk.version);
            err != SnapshotError::Ok)
        {
            return err;
        }
    }
    out = writer.Finish();
    return SnapshotError::Ok;
}

SnapshotError SnapshotArchive::Parse(std::span<const std::uint8_t> bytes, SnapshotArchive& out)
{
    out = SnapshotArchive{};
    SnapshotReader reader;
    if (const SnapshotError err = SnapshotReader::Open(bytes, reader); err != SnapshotError::Ok)
    {
        return err;
    }
    out.m_header = reader.Header();
    out.m_chunks.reserve(reader.Chunks().size());
    for (const SnapshotChunkView& view : reader.Chunks())
    {
        out.m_chunks.push_back(SnapshotChunk{
            .id = view.id,
            .version = view.version,
            .data = {view.data.begin(), view.data.end()},
        });
    }
    return SnapshotError::Ok;
}

bool XorRleEncode(std::span<const std::uint8_t> base, std::span<const std::uint8_t> target,
                  std::vector<std::uint8_t>& out_delta)
{
    out_delta.clear();
    if (base.size() != target.size())
    {
        return false;
    }
    if constexpr (sizeof(std::size_t) > sizeof(std::uint32_t))
    {
        if (base.size() > std::numeric_limits<std::uint32_t>::max())
        {
            return false;
        }
    }

    const std::size_t total = base.size();
    std::size_t pos = 0;
    while (pos < total)
    {
        if (base[pos] == target[pos])
        {
            const std::size_t zeros = CountZeroXorRun(base, target, pos);
            EmitZeroRun(out_delta, zeros);
            pos += zeros;
        }
        else
        {
            const std::size_t end = FindNextZeroRun(base, target, pos);
            EmitLiteralRun(out_delta, base, target, pos, end - pos);
            pos = end;
        }
    }
    return true;
}

bool XorRleApplyInPlace(std::span<std::uint8_t> state, std::span<const std::uint8_t> delta)
{
    std::size_t state_pos = 0;
    std::size_t delta_pos = 0;
    while (delta_pos < delta.size())
    {
        const auto run = DecodeNextRun(delta, delta_pos);
        if (!run || run->count > state.size() - state_pos)
        {
            return false;
        }
        if (run->literal)
        {
            if (run->count > delta.size() - delta_pos)
            {
                return false;
            }
            for (std::size_t i = 0; i < run->count; ++i)
            {
                state[state_pos + i] ^= delta[delta_pos + i];
            }
            delta_pos += run->count;
        }
        state_pos += run->count;
    }
    return state_pos == state.size();
}

bool XorRleDecode(std::span<const std::uint8_t> base, std::span<const std::uint8_t> delta,
                  std::vector<std::uint8_t>& out_target)
{
    out_target.assign(base.begin(), base.end());
    if (!XorRleApplyInPlace(out_target, delta))
    {
        out_target.clear();
        return false;
    }
    return true;
}

CLZ4DeltaCodec::CLZ4DeltaCodec()
{
    const auto state_bytes = static_cast<std::size_t>(LZ4_sizeofState());
    m_lz4_state.resize((state_bytes + sizeof(std::uint64_t) - 1U) / sizeof(std::uint64_t), 0U);
}

void CLZ4DeltaCodec::Reserve(std::size_t raw_bytes)
{
    if (m_xor_scratch.capacity() < raw_bytes)
    {
        m_xor_scratch.reserve(raw_bytes);
    }
}

bool CLZ4DeltaCodec::Encode(std::span<const std::uint8_t> base,
                            std::span<const std::uint8_t> target,
                            std::vector<std::uint8_t>& out_delta)
{
    out_delta.clear();
    if (base.size() != target.size())
    {
        return false;
    }
    if (base.size() > static_cast<std::size_t>(LZ4_MAX_INPUT_SIZE))
    {
        return false;
    }

    const std::size_t total = base.size();
    m_xor_scratch.resize(total);
    std::size_t i = 0;
    for (; i + sizeof(std::uint64_t) <= total; i += sizeof(std::uint64_t))
    {
        std::uint64_t a = 0;
        std::uint64_t b = 0;
        std::memcpy(&a, base.data() + i, sizeof(a));
        std::memcpy(&b, target.data() + i, sizeof(b));
        const std::uint64_t diff = a ^ b;
        std::memcpy(m_xor_scratch.data() + i, &diff, sizeof(diff));
    }
    for (; i < total; ++i)
    {
        m_xor_scratch[i] = static_cast<std::uint8_t>(base[i] ^ target[i]);
    }

    constexpr std::size_t kDeltaHeaderBytes = sizeof(std::uint32_t);
    const int max_dst = LZ4_compressBound(static_cast<int>(total));
    if (max_dst <= 0)
    {
        return false;
    }
    m_compress_scratch.resize(kDeltaHeaderBytes + static_cast<std::size_t>(max_dst));
    core::WriteInt<std::uint32_t, false>(m_compress_scratch.data(),
                                         static_cast<std::uint32_t>(total));

    const int written = LZ4_compress_fast_extState(
        m_lz4_state.data(), reinterpret_cast<const char*>(m_xor_scratch.data()),
        reinterpret_cast<char*>(m_compress_scratch.data() + kDeltaHeaderBytes),
        static_cast<int>(total), max_dst, 1);
    if (written <= 0)
    {
        out_delta.clear();
        return false;
    }
    const std::size_t final_size = kDeltaHeaderBytes + static_cast<std::size_t>(written);
    out_delta.assign(m_compress_scratch.data(), m_compress_scratch.data() + final_size);
    return true;
}

bool CLZ4DeltaCodec::Compress(std::span<const std::uint8_t> raw,
                              std::vector<std::uint8_t>& out_compressed)
{
    out_compressed.clear();
    if (raw.size() > static_cast<std::size_t>(LZ4_MAX_INPUT_SIZE))
    {
        return false;
    }
    constexpr std::size_t kHeaderBytes = sizeof(std::uint32_t);
    const int max_dst = LZ4_compressBound(static_cast<int>(raw.size()));
    if (max_dst <= 0)
    {
        return false;
    }
    m_compress_scratch.resize(kHeaderBytes + static_cast<std::size_t>(max_dst));
    core::WriteInt<std::uint32_t, false>(m_compress_scratch.data(),
                                         static_cast<std::uint32_t>(raw.size()));
    const int written = LZ4_compress_fast_extState(
        m_lz4_state.data(), reinterpret_cast<const char*>(raw.data()),
        reinterpret_cast<char*>(m_compress_scratch.data() + kHeaderBytes),
        static_cast<int>(raw.size()), max_dst, 1);
    if (written <= 0)
    {
        return false;
    }
    const std::size_t final_size = kHeaderBytes + static_cast<std::size_t>(written);
    out_compressed.assign(m_compress_scratch.data(), m_compress_scratch.data() + final_size);
    return true;
}

bool CLZ4DeltaCodec::Decompress(std::span<const std::uint8_t> compressed,
                                std::vector<std::uint8_t>& out_raw) const
{
    out_raw.clear();
    constexpr std::size_t kHeaderBytes = sizeof(std::uint32_t);
    if (compressed.size() < kHeaderBytes)
    {
        return false;
    }
    const auto expected = core::ReadInt<std::uint32_t, false>(compressed.data());
    if (expected == 0U)
    {
        return compressed.size() == kHeaderBytes;
    }
    out_raw.resize(expected);
    const int decoded = LZ4_decompress_safe(
        reinterpret_cast<const char*>(compressed.data() + kHeaderBytes),
        reinterpret_cast<char*>(out_raw.data()), static_cast<int>(compressed.size() - kHeaderBytes),
        static_cast<int>(expected));
    if (decoded < 0 || std::cmp_not_equal(decoded, expected))
    {
        out_raw.clear();
        return false;
    }
    return true;
}

bool CLZ4DeltaCodec::ApplyInPlace(std::span<std::uint8_t> state,
                                  std::span<const std::uint8_t> delta) const
{
    constexpr std::size_t kDeltaHeaderBytes = sizeof(std::uint32_t);
    if (delta.size() < kDeltaHeaderBytes)
    {
        return false;
    }
    const auto expected = core::ReadInt<std::uint32_t, false>(delta.data());
    if (expected != state.size())
    {
        return false;
    }
    if (expected == 0U)
    {
        return delta.size() == kDeltaHeaderBytes;
    }

    m_xor_scratch.resize(expected);
    const int decoded = LZ4_decompress_safe(
        reinterpret_cast<const char*>(delta.data() + kDeltaHeaderBytes),
        reinterpret_cast<char*>(m_xor_scratch.data()),
        static_cast<int>(delta.size() - kDeltaHeaderBytes), static_cast<int>(expected));
    if (decoded < 0 || std::cmp_not_equal(decoded, expected))
    {
        return false;
    }

    std::size_t i = 0;
    for (; i + sizeof(std::uint64_t) <= state.size(); i += sizeof(std::uint64_t))
    {
        std::uint64_t s = 0;
        std::uint64_t x = 0;
        std::memcpy(&s, state.data() + i, sizeof(s));
        std::memcpy(&x, m_xor_scratch.data() + i, sizeof(x));
        const std::uint64_t out = s ^ x;
        std::memcpy(state.data() + i, &out, sizeof(out));
    }
    for (; i < state.size(); ++i)
    {
        state[i] = static_cast<std::uint8_t>(state[i] ^ m_xor_scratch[i]);
    }
    return true;
}

bool CLZ4DeltaCodec::Decode(std::span<const std::uint8_t> base, std::span<const std::uint8_t> delta,
                            std::vector<std::uint8_t>& out_target) const
{
    out_target.assign(base.begin(), base.end());
    if (!ApplyInPlace(out_target, delta))
    {
        out_target.clear();
        return false;
    }
    return true;
}

RewindBuffer::RewindBuffer(RewindConfig config) : m_config(config)
{
    if (m_config.keyframe_interval == 0U)
    {
        m_config.keyframe_interval = 1U;
    }
}

void RewindBuffer::Clear()
{
    m_gops.clear();
    m_active_keyframe.clear();
    m_frame_count = 0;
    m_stored_bytes = 0;
}

bool RewindBuffer::DecodeKeyframe(const Gop& gop, std::vector<std::uint8_t>& out_bytes) const
{
    if (!gop.keyframe_compressed)
    {
        out_bytes = gop.keyframe;
        return true;
    }
    return m_codec.Decompress(gop.keyframe, out_bytes);
}

void RewindBuffer::PushKeyframe(std::uint64_t vsync, std::span<const std::uint8_t> raw_bytes)
{
    Gop gop;
    gop.keyframe_vsync = vsync;
    gop.keyframe_raw_size = raw_bytes.size();
    std::vector<std::uint8_t> compressed;
    if (m_codec.Compress(raw_bytes, compressed) && compressed.size() < raw_bytes.size())
    {
        gop.keyframe_compressed = true;
        gop.keyframe = std::move(compressed);
    }
    else
    {
        gop.keyframe_compressed = false;
        gop.keyframe.assign(raw_bytes.begin(), raw_bytes.end());
    }
    gop.total_bytes = gop.keyframe.size();
    m_stored_bytes += gop.total_bytes;
    ++m_frame_count;
    m_gops.push_back(std::move(gop));
    m_active_keyframe.assign(raw_bytes.begin(), raw_bytes.end());
}

void RewindBuffer::EvictToBudget(std::uint64_t latest_vsync,
                                 std::span<const std::uint8_t> latest_bytes)
{
    while (m_gops.size() > 1U && m_stored_bytes > m_config.max_memory_bytes)
    {
        const Gop& oldest = m_gops.front();
        m_stored_bytes -= oldest.total_bytes;
        m_frame_count -= 1U + oldest.deltas.size();
        m_gops.pop_front();
    }
    if (m_stored_bytes > m_config.max_memory_bytes)
    {
        Clear();
        PushKeyframe(latest_vsync, latest_bytes);
    }
}

bool RewindBuffer::Push(std::uint64_t vsync, std::span<const std::uint8_t> raw_bytes)
{
    if (raw_bytes.size() > m_config.max_memory_bytes)
    {
        return false;
    }
    m_codec.Reserve(raw_bytes.size());
    const bool can_delta = !m_gops.empty() &&
                           (1U + m_gops.back().deltas.size() < m_config.keyframe_interval) &&
                           (raw_bytes.size() == m_gops.back().keyframe_raw_size) &&
                           (m_active_keyframe.size() == raw_bytes.size());
    if (can_delta)
    {
        std::vector<std::uint8_t> delta;
        if (m_codec.Encode(m_active_keyframe, raw_bytes, delta) && delta.size() <= raw_bytes.size())
        {
            const std::size_t delta_bytes = delta.size();
            m_gops.back().deltas.push_back(DeltaFrame{.vsync = vsync, .delta = std::move(delta)});
            m_gops.back().total_bytes += delta_bytes;
            m_stored_bytes += delta_bytes;
            ++m_frame_count;
            EvictToBudget(vsync, raw_bytes);
            return true;
        }
    }
    PushKeyframe(vsync, raw_bytes);
    EvictToBudget(vsync, raw_bytes);
    return true;
}

bool RewindBuffer::Pop(std::uint64_t& out_vsync, std::vector<std::uint8_t>& out_bytes)
{
    if (m_gops.empty())
    {
        return false;
    }
    Gop& top = m_gops.back();
    if (top.deltas.empty())
    {
        out_vsync = top.keyframe_vsync;
        const bool ok = DecodeKeyframe(top, out_bytes);
        m_stored_bytes -= top.total_bytes;
        --m_frame_count;
        m_gops.pop_back();
        if (m_gops.empty())
        {
            m_active_keyframe.clear();
        }
        else
        {
            (void)DecodeKeyframe(m_gops.back(), m_active_keyframe);
        }
        return ok;
    }

    const DeltaFrame popped = std::move(top.deltas.back());
    top.deltas.pop_back();
    out_vsync = popped.vsync;
    top.total_bytes -= popped.delta.size();
    m_stored_bytes -= popped.delta.size();
    --m_frame_count;
    return m_codec.Decode(m_active_keyframe, popped.delta, out_bytes);
}

bool RewindBuffer::PeekAt(std::size_t index, std::uint64_t& out_vsync,
                          std::vector<std::uint8_t>& out_bytes) const
{
    if (index >= m_frame_count)
    {
        return false;
    }
    const Gop* target_gop = nullptr;
    std::size_t local = 0;
    std::size_t cursor = 0;
    for (const Gop& gop : m_gops)
    {
        const std::size_t gop_frames = 1U + gop.deltas.size();
        if (index < cursor + gop_frames)
        {
            target_gop = &gop;
            local = index - cursor;
            break;
        }
        cursor += gop_frames;
    }
    if (target_gop == nullptr)
    {
        return false;
    }
    if (local == 0U)
    {
        out_vsync = target_gop->keyframe_vsync;
        return DecodeKeyframe(*target_gop, out_bytes);
    }
    const DeltaFrame& frame = target_gop->deltas[local - 1U];
    out_vsync = frame.vsync;
    if (target_gop == &m_gops.back() && m_active_keyframe.size() == target_gop->keyframe_raw_size)
    {
        return m_codec.Decode(m_active_keyframe, frame.delta, out_bytes);
    }
    std::vector<std::uint8_t> base;
    if (!DecodeKeyframe(*target_gop, base))
    {
        return false;
    }
    return m_codec.Decode(base, frame.delta, out_bytes);
}

std::optional<std::uint64_t> RewindBuffer::VSyncAt(std::size_t index) const
{
    if (index >= m_frame_count)
    {
        return std::nullopt;
    }
    std::size_t cursor = 0;
    for (const Gop& gop : m_gops)
    {
        const std::size_t gop_frames = 1U + gop.deltas.size();
        if (index < cursor + gop_frames)
        {
            const std::size_t local = index - cursor;
            return local == 0U ? gop.keyframe_vsync : gop.deltas[local - 1U].vsync;
        }
        cursor += gop_frames;
    }
    return std::nullopt;
}

void RewindBuffer::TruncateTo(std::size_t keep_count)
{
    if (keep_count >= m_frame_count)
    {
        return;
    }
    if (keep_count == 0U)
    {
        Clear();
        return;
    }
    std::uint64_t dummy_vsync = 0;
    std::vector<std::uint8_t> dummy_bytes;
    while (m_frame_count > keep_count && Pop(dummy_vsync, dummy_bytes))
    {
    }
}

}
