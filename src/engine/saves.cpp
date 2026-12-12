#include "engine/saves.h"

#include "psx/snapshot.h"
#include "psx/video.h"

#include "core/endian.h"
#include "core/fs.h"
#include "core/log.h"
#include "engine/worker.h"
#include "platform/platform.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace engine
{
namespace
{
constexpr std::size_t kRgbBytesPerPixel = 3U;
constexpr std::size_t kSlotChunkHeaderBytes = 20U;
constexpr std::size_t kSlotTimestampOffset = 4U;
constexpr std::size_t kSlotThumbWidthOffset = 12U;
constexpr std::size_t kSlotThumbHeightOffset = 16U;
constexpr std::uint32_t kMaxThumbWidth = 640U;
constexpr std::uint32_t kMaxThumbHeight = 480U;
constexpr int kTmYearBase = 1900;
constexpr std::size_t kTimestampBufSize = 32U;

bool ExtractSlotChunkIntoSummary(std::span<const std::uint8_t> data, SaveSlotSummary& out)
{
    if (data.size() < kSlotChunkHeaderBytes)
    {
        return false;
    }
    out.frame = core::ReadLe32(data.data());
    out.timestamp_sec =
        static_cast<std::int64_t>(core::ReadLe64(data.data() + kSlotTimestampOffset));
    const std::uint32_t tw = core::ReadLe32(data.data() + kSlotThumbWidthOffset);
    const std::uint32_t th = core::ReadLe32(data.data() + kSlotThumbHeightOffset);
    if (tw > kMaxThumbWidth || th > kMaxThumbHeight)
    {
        return false;
    }
    const std::size_t expected =
        kSlotChunkHeaderBytes + (static_cast<std::size_t>(tw) * th * kRgbBytesPerPixel);
    if (data.size() != expected)
    {
        return false;
    }
    out.thumb_w = tw;
    out.thumb_h = th;
    const auto pixels = data.subspan(kSlotChunkHeaderBytes);
    out.thumb_rgb.assign(pixels.begin(), pixels.end());
    return true;
}

bool EncodeSlotChunk(const SnapshotSlotMeta& meta, std::vector<std::uint8_t>& out)
{
    if (meta.thumb_w > kMaxThumbWidth || meta.thumb_h > kMaxThumbHeight)
    {
        return false;
    }
    const std::size_t expected_rgb =
        static_cast<std::size_t>(meta.thumb_w) * meta.thumb_h * kRgbBytesPerPixel;
    if (meta.thumb_rgb.size() != expected_rgb)
    {
        return false;
    }
    out.clear();
    out.reserve(kSlotChunkHeaderBytes + expected_rgb);
    core::AppendLe<std::uint32_t>(out, meta.frame);
    core::AppendLe<std::uint64_t>(out, static_cast<std::uint64_t>(meta.timestamp_sec));
    core::AppendLe<std::uint32_t>(out, meta.thumb_w);
    core::AppendLe<std::uint32_t>(out, meta.thumb_h);
    out.insert(out.end(), meta.thumb_rgb.begin(), meta.thumb_rgb.end());
    return true;
}

bool ExtractSummaryFromReader(const psx::SnapshotReader& reader, SaveSlotSummary& out)
{
    if (const auto slot_chunk = reader.FindChunk(kChunkSlot))
    {
        return ExtractSlotChunkIntoSummary(slot_chunk->data, out);
    }
    psx::SnapshotMeta decoded{};
    if (const auto meta = reader.FindChunk(psx::kChunkMeta);
        meta && psx::DecodeSnapshotMeta(meta->data, decoded))
    {
        out.frame = decoded.frame;
        return true;
    }
    return false;
}

struct SnapshotBytes
{
    core::MappedFile mapped;
    std::optional<std::vector<std::uint8_t>> fallback;
    std::span<const std::uint8_t> data;
};

bool LoadSnapshotBytes(const std::filesystem::path& path, bool sequential, SnapshotBytes& out,
                       std::string& error_out)
{
    out.mapped = core::MappedFile::Open(path, sequential);
    if (out.mapped.IsOpen())
    {
        out.data = out.mapped.Bytes();
        return true;
    }
    out.fallback = core::ReadFileBytes(path, &error_out);
    if (!out.fallback)
    {
        return false;
    }
    out.data = *out.fallback;
    return true;
}

} // namespace

std::filesystem::path SaveStatePath(const std::filesystem::path& save_dir, int slot)
{
    if (save_dir.empty() || slot < 1 || slot > kSaveStateSlotCount)
    {
        return {};
    }
    return save_dir / "states" / std::format("slot_{}.b3s", slot);
}

std::filesystem::path SuspendStatePath(const std::filesystem::path& save_dir)
{
    if (save_dir.empty())
    {
        return {};
    }
    return save_dir / "states" / "suspend.b3s";
}

SuspendStateStatus InspectSuspendState(const std::filesystem::path& path)
{
    std::error_code ec;
    const bool present = std::filesystem::exists(path, ec);
    if (ec)
    {
        core::Log::Error("state", "could not inspect suspend state \"{}\": {}", path.string(),
                         ec.message());
        return SuspendStateStatus::Failed;
    }
    return present ? SuspendStateStatus::Present : SuspendStateStatus::Missing;
}

std::filesystem::path AutoSaveStatePath(const std::filesystem::path& save_dir)
{
    if (save_dir.empty())
    {
        return {};
    }
    return save_dir / "states" / "autosave.b3s";
}

std::vector<std::uint8_t> DownscaleRgb24(std::span<const std::uint8_t> src_rgb, int src_w,
                                         int src_h, std::uint32_t dst_w, std::uint32_t dst_h)
{
    if (src_w <= 0 || src_h <= 0 || dst_w == 0U || dst_h == 0U)
    {
        return {};
    }
    const auto sw = static_cast<std::size_t>(src_w);
    const auto sh = static_cast<std::size_t>(src_h);
    if (src_rgb.size() < sw * sh * kRgbBytesPerPixel)
    {
        return {};
    }
    std::vector<std::uint8_t> out(static_cast<std::size_t>(dst_w) * dst_h * kRgbBytesPerPixel, 0U);
    for (std::uint32_t y = 0U; y < dst_h; ++y)
    {
        const std::size_t sy = std::min(((static_cast<std::size_t>(y) * 2U) + 1U) * sh /
                                            (static_cast<std::size_t>(dst_h) * 2U),
                                        sh - 1U);
        for (std::uint32_t x = 0U; x < dst_w; ++x)
        {
            const std::size_t sx = std::min(((static_cast<std::size_t>(x) * 2U) + 1U) * sw /
                                                (static_cast<std::size_t>(dst_w) * 2U),
                                            sw - 1U);
            const std::size_t src_off = ((sy * sw) + sx) * kRgbBytesPerPixel;
            const std::size_t dst_off =
                ((static_cast<std::size_t>(y) * dst_w) + x) * kRgbBytesPerPixel;
            out[dst_off] = src_rgb[src_off];
            out[dst_off + 1U] = src_rgb[src_off + 1U];
            out[dst_off + 2U] = src_rgb[src_off + 2U];
        }
    }
    return out;
}

SaveSlotSummary InspectSaveSlotFile(const std::filesystem::path& path, int slot)
{
    SaveSlotSummary out{.slot = slot};
    std::error_code ec;
    if (path.empty() || !std::filesystem::exists(path, ec))
    {
        return out;
    }
    SnapshotBytes loaded;
    std::string io_err;
    if (!LoadSnapshotBytes(path, /*sequential=*/false, loaded, io_err))
    {
        out.occupied = true;
        out.corrupted = true;
        out.error = io_err.empty() ? "cannot read save state" : io_err;
        return out;
    }
    psx::SnapshotReader reader;
    if (const psx::SnapshotError err = psx::SnapshotReader::Open(loaded.data, reader);
        err != psx::SnapshotError::Ok)
    {
        out.occupied = true;
        out.corrupted = true;
        out.error = std::string(SnapshotErrorString(err));
        return out;
    }
    if (!ExtractSummaryFromReader(reader, out))
    {
        out.occupied = true;
        out.corrupted = true;
        out.error = "missing or invalid metadata chunk";
        return out;
    }
    out.occupied = true;
    return out;
}

psx::SnapshotError AttachSlotMeta(std::span<const std::uint8_t> snapshot_bytes,
                                  const SnapshotSlotMeta& meta,
                                  std::vector<std::uint8_t>& out_bytes)
{
    std::vector<std::uint8_t> slot_bytes;
    if (!EncodeSlotChunk(meta, slot_bytes))
    {
        return psx::SnapshotError::InvalidPayload;
    }
    psx::SnapshotReader reader;
    if (const psx::SnapshotError err = psx::SnapshotReader::Open(snapshot_bytes, reader);
        err != psx::SnapshotError::Ok)
    {
        return err;
    }
    psx::SnapshotWriter writer(reader.Header().vsync_count, reader.Header().flags);
    for (const psx::SnapshotChunkView& chunk : reader.Chunks())
    {
        if (chunk.id == kChunkSlot)
        {
            continue;
        }
        if (const psx::SnapshotError err = writer.AddChunk(chunk.id, chunk.data, chunk.version);
            err != psx::SnapshotError::Ok)
        {
            return err;
        }
    }
    if (const psx::SnapshotError err = writer.AddChunk(kChunkSlot, slot_bytes);
        err != psx::SnapshotError::Ok)
    {
        return err;
    }
    writer.FinishInto(out_bytes);
    return psx::SnapshotError::Ok;
}

bool PreviewSnapshotVisuals(std::span<const std::uint8_t> snapshot_bytes, psx::IVideo& video)
{
    psx::SnapshotReader reader;
    if (psx::SnapshotReader::Open(snapshot_bytes, reader) != psx::SnapshotError::Ok)
    {
        return false;
    }
    const auto vram = reader.FindChunk(psx::kChunkVram);
    const auto gpu = reader.FindChunk(psx::kChunkGpu);
    if (!vram || !gpu)
    {
        return false;
    }
    return video.RestoreSnapshot(vram->data, gpu->data);
}

bool WriteSnapshotBytes(const std::filesystem::path& path, std::vector<std::uint8_t> bytes,
                        DiskWorker* worker, std::string* error_out)
{
    if (path.empty() || bytes.empty())
    {
        if (error_out != nullptr)
        {
            *error_out = "empty snapshot path or payload";
        }
        return false;
    }
    if (worker != nullptr)
    {
        if (!worker->EnqueueAtomicWrite(path, std::move(bytes)))
        {
            if (error_out != nullptr)
            {
                *error_out = "disk queue full";
            }
            return false;
        }
        return true;
    }
    return core::WriteFileAtomic(path, bytes, error_out);
}

psx::SnapshotError WriteSaveSlotArchive(const std::filesystem::path& path,
                                        const psx::SnapshotArchive& archive, std::string& error_out)
{
    error_out.clear();
    if (path.empty())
    {
        error_out = "save directory is unavailable";
        return psx::SnapshotError::InvalidPayload;
    }
    std::vector<std::uint8_t> bytes;
    if (const psx::SnapshotError err = archive.Serialize(bytes); err != psx::SnapshotError::Ok)
    {
        error_out = std::string(SnapshotErrorString(err));
        return err;
    }
    if (!WriteSnapshotBytes(path, std::move(bytes), nullptr, &error_out))
    {
        return psx::SnapshotError::InvalidPayload;
    }
    return psx::SnapshotError::Ok;
}

psx::SnapshotError ReadSaveSlotArchive(const std::filesystem::path& path,
                                       psx::SnapshotArchive& archive_out, std::string& error_out)
{
    error_out.clear();
    SnapshotBytes loaded;
    if (!LoadSnapshotBytes(path, /*sequential=*/true, loaded, error_out))
    {
        if (error_out.empty())
        {
            error_out = "save state file not found";
        }
        return psx::SnapshotError::TruncatedHeader;
    }
    const psx::SnapshotError err = psx::SnapshotArchive::Parse(loaded.data, archive_out);
    if (err != psx::SnapshotError::Ok)
    {
        error_out = std::string(SnapshotErrorString(err));
    }
    return err;
}

bool DeleteSaveSlotFile(const std::filesystem::path& path)
{
    std::error_code ec;
    return !path.empty() && std::filesystem::remove(path, ec);
}

std::string FormatSlotTimestamp(std::int64_t timestamp_sec)
{
    if (timestamp_sec <= 0)
    {
        return "Saved";
    }
    std::tm tm_val{};
    if (!core::LocalTimePlatform(static_cast<std::time_t>(timestamp_sec), tm_val))
    {
        return "Saved";
    }
    std::array<char, kTimestampBufSize> buf{};
    const int n = std::snprintf(buf.data(), buf.size(), "%04d-%02d-%02d %02d:%02d",
                                tm_val.tm_year + kTmYearBase, tm_val.tm_mon + 1, tm_val.tm_mday,
                                tm_val.tm_hour, tm_val.tm_min);
    return n > 0 ? std::string(buf.data(), static_cast<std::size_t>(n)) : std::string("Saved");
}

}
