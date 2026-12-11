#include "psx/snapshot.h"

#include "core/endian.h"
#include "core/memory.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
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
constexpr std::size_t kMetaPointerWidthOffset = 4U;
constexpr std::size_t kMetaImageCountOffset = 8U;
constexpr std::size_t kMetaFrameOffset = 12U;
constexpr std::uint32_t kCrc32Poly = 0xEDB88320U;
constexpr std::uint32_t kCrc32Init = 0xFFFFFFFFU;
constexpr std::size_t kBitsPerByte = 8U;

std::uint32_t ComputePayloadCrc32(std::span<const std::uint8_t> payload) noexcept
{
    std::uint32_t crc = kCrc32Init;
    for (const std::uint8_t byte : payload)
    {
        crc ^= byte;
        for (std::size_t b = 0U; b < kBitsPerByte; ++b)
        {
            const std::uint32_t mask = (crc & 1U) != 0U ? kCrc32Poly : 0U;
            crc = (crc >> 1U) ^ mask;
        }
    }
    return ~crc;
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
    core::MemoryCopy(id.bytes.data(), payload.data() + offset, id.bytes.size());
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

}

std::array<std::uint8_t, kSnapshotMetaBytes> EncodeSnapshotMeta(const SnapshotMeta& meta) noexcept
{
    std::array<std::uint8_t, kSnapshotMetaBytes> bytes{};
    core::WriteInt<std::uint32_t, false>(bytes.data(), meta.abi_version);
    core::WriteInt<std::uint32_t, false>(bytes.data() + kMetaPointerWidthOffset,
                                         meta.pointer_width);
    core::WriteInt<std::uint32_t, false>(bytes.data() + kMetaImageCountOffset, meta.image_count);
    core::WriteInt<std::uint32_t, false>(bytes.data() + kMetaFrameOffset, meta.frame);
    return bytes;
}

bool DecodeSnapshotMeta(std::span<const std::uint8_t> data, SnapshotMeta& out) noexcept
{
    if (data.size() != kSnapshotMetaBytes)
    {
        return false;
    }
    out.abi_version = core::ReadLe32(data.data());
    out.pointer_width = core::ReadLe32(data.data() + kMetaPointerWidthOffset);
    out.image_count = core::ReadLe32(data.data() + kMetaImageCountOffset);
    out.frame = core::ReadLe32(data.data() + kMetaFrameOffset);
    return true;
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
    case SnapshotError::NotAtBoundary:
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

void SnapshotWriter::AttachBuffer(std::span<std::uint8_t> storage) noexcept
{
    m_ext_storage = storage;
    m_ext_used = storage.size() >= kSnapshotHeaderSize ? kSnapshotHeaderSize : 0U;
}

void SnapshotWriter::Reset(std::uint64_t vsync_count, std::uint32_t flags)
{
    m_vsync_count = vsync_count;
    m_flags = flags;
    m_chunk_ids.clear();
    m_payload.clear();
    m_ext_used = m_ext_storage.size() >= kSnapshotHeaderSize ? kSnapshotHeaderSize : 0U;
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
    if (!m_ext_storage.empty())
    {
        if (m_ext_used < kSnapshotHeaderSize || record_bytes > m_ext_storage.size() - m_ext_used)
        {
            return SnapshotError::OversizedChunk;
        }
        m_chunk_ids.push_back(id);
        std::uint8_t* dst = m_ext_storage.data() + m_ext_used;
        core::MemoryCopy(dst, id.bytes.data(), id.bytes.size());
        core::WriteInt<std::uint32_t, false>(dst + kChunkSizeOffset,
                                             static_cast<std::uint32_t>(data.size()));
        core::WriteInt<std::uint32_t, false>(dst + kChunkVersionOffset, chunk_version);
        if (!data.empty())
        {
            core::MemoryCopy(dst + kSnapshotChunkHeaderSize, data.data(), data.size());
        }
        m_ext_used += record_bytes;
        return SnapshotError::Ok;
    }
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
    core::AppendLe<std::uint32_t>(m_payload, static_cast<std::uint32_t>(data.size()));
    core::AppendLe<std::uint32_t>(m_payload, chunk_version);
    m_payload.insert(m_payload.end(), data.begin(), data.end());
    return SnapshotError::Ok;
}

std::span<const std::uint8_t> SnapshotWriter::FinishInPlace()
{
    if (m_ext_storage.size() < kSnapshotHeaderSize || m_ext_used < kSnapshotHeaderSize)
    {
        return {};
    }
    std::uint8_t* hdr = m_ext_storage.data();
    const std::uint32_t crc = ComputePayloadCrc32(
        {m_ext_storage.data() + kSnapshotHeaderSize, m_ext_used - kSnapshotHeaderSize});
    core::MemoryCopy(hdr, kSnapshotMagic.data(), kSnapshotMagic.size());
    core::WriteInt<std::uint32_t, false>(hdr + kHeaderVersionOffset, kSnapshotFormatVersion);
    core::WriteInt<std::uint32_t, false>(hdr + kHeaderFlagsOffset, m_flags);
    core::WriteInt<std::uint64_t, false>(hdr + kHeaderVsyncOffset, m_vsync_count);
    core::WriteInt<std::uint32_t, false>(hdr + kHeaderChunkCountOffset,
                                         static_cast<std::uint32_t>(m_chunk_ids.size()));
    core::WriteInt<std::uint32_t, false>(hdr + kHeaderCrcOffset, crc);
    return {m_ext_storage.data(), m_ext_used};
}

void SnapshotWriter::FinishInto(std::vector<std::uint8_t>& out) const
{
    if (!m_ext_storage.empty() && m_ext_used >= kSnapshotHeaderSize)
    {
        out.resize(m_ext_used);
        core::MemoryCopy(out.data(), m_ext_storage.data(), m_ext_used);
        const std::uint32_t crc = ComputePayloadCrc32(
            {out.data() + kSnapshotHeaderSize, m_ext_used - kSnapshotHeaderSize});
        core::MemoryCopy(out.data(), kSnapshotMagic.data(), kSnapshotMagic.size());
        core::WriteInt<std::uint32_t, false>(out.data() + kHeaderVersionOffset,
                                             kSnapshotFormatVersion);
        core::WriteInt<std::uint32_t, false>(out.data() + kHeaderFlagsOffset, m_flags);
        core::WriteInt<std::uint64_t, false>(out.data() + kHeaderVsyncOffset, m_vsync_count);
        core::WriteInt<std::uint32_t, false>(out.data() + kHeaderChunkCountOffset,
                                             static_cast<std::uint32_t>(m_chunk_ids.size()));
        core::WriteInt<std::uint32_t, false>(out.data() + kHeaderCrcOffset, crc);
        return;
    }
    const std::uint32_t crc = ComputePayloadCrc32(m_payload);
    out.clear();
    out.reserve(kSnapshotHeaderSize + m_payload.size());
    for (const char ch : kSnapshotMagic)
    {
        out.push_back(static_cast<std::uint8_t>(ch));
    }
    core::AppendLe<std::uint32_t>(out, kSnapshotFormatVersion);
    core::AppendLe<std::uint32_t>(out, m_flags);
    core::AppendLe<std::uint64_t>(out, m_vsync_count);
    core::AppendLe<std::uint32_t>(out, static_cast<std::uint32_t>(m_chunk_ids.size()));
    core::AppendLe<std::uint32_t>(out, crc);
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
    if (header.payload_crc32 != 0U && header.payload_crc32 != ComputePayloadCrc32(payload))
    {
        return SnapshotError::InvalidPayload;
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

}
