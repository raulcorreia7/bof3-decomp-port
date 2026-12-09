#include "engine/saves.h"

#include "psx/snapshot.h"

#include "core/endian.h"
#include "core/fs.h"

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
#include <vector>

namespace engine
{
namespace
{
constexpr std::size_t kRgbBytesPerPixel = 3U;
constexpr std::size_t kMetaMinBytes = 16U;
constexpr std::size_t kMetaExtendedHeaderBytes = 32U;
constexpr std::size_t kMetaFrameOffset = 12U;
constexpr std::size_t kMetaTimestampOffset = 16U;
constexpr std::size_t kMetaThumbWidthOffset = 24U;
constexpr std::size_t kMetaThumbHeightOffset = 28U;
constexpr std::uint32_t kMaxThumbWidth = 640U;
constexpr std::uint32_t kMaxThumbHeight = 480U;
constexpr int kTmYearBase = 1900;
constexpr std::size_t kTimestampBufSize = 32U;

bool ToLocalTime(std::time_t raw, std::tm& out)
{
#ifdef _WIN32
    return localtime_s(&out, &raw) == 0;
#else
    return localtime_r(&raw, &out) != nullptr;
#endif
}

bool ExtractMetaIntoSummary(std::span<const std::uint8_t> data, SaveSlotSummary& out)
{
    if (data.size() < kMetaMinBytes)
    {
        return false;
    }
    out.frame = core::ReadLe32(data.data() + kMetaFrameOffset);
    if (data.size() == kMetaMinBytes)
    {
        return true;
    }
    if (data.size() < kMetaExtendedHeaderBytes)
    {
        return false;
    }
    out.timestamp_sec =
        static_cast<std::int64_t>(core::ReadLe64(data.data() + kMetaTimestampOffset));
    const std::uint32_t tw = core::ReadLe32(data.data() + kMetaThumbWidthOffset);
    const std::uint32_t th = core::ReadLe32(data.data() + kMetaThumbHeightOffset);
    if (tw > kMaxThumbWidth || th > kMaxThumbHeight)
    {
        return false;
    }
    const std::size_t expected =
        kMetaExtendedHeaderBytes + (static_cast<std::size_t>(tw) * th * kRgbBytesPerPixel);
    if (data.size() != expected)
    {
        return false;
    }
    out.thumb_w = tw;
    out.thumb_h = th;
    const auto pixels = data.subspan(kMetaExtendedHeaderBytes);
    out.thumb_rgb.assign(pixels.begin(), pixels.end());
    return true;
}

}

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
    const core::MappedFile mapped = core::MappedFile::Open(path, /*sequential=*/false);
    std::optional<std::vector<std::uint8_t>> fallback;
    std::span<const std::uint8_t> data;
    if (mapped.IsOpen())
    {
        data = mapped.Bytes();
    }
    else
    {
        std::string io_err;
        fallback = core::ReadFileBytes(path, &io_err);
        if (!fallback)
        {
            out.occupied = true;
            out.corrupted = true;
            out.error = io_err.empty() ? "cannot read save state" : io_err;
            return out;
        }
        data = *fallback;
    }
    psx::SnapshotReader reader;
    if (const psx::SnapshotError err = psx::SnapshotReader::Open(data, reader);
        err != psx::SnapshotError::Ok)
    {
        out.occupied = true;
        out.corrupted = true;
        out.error = std::string(SnapshotErrorString(err));
        return out;
    }
    const auto meta = reader.FindChunk(psx::kChunkMeta);
    if (!meta || !ExtractMetaIntoSummary(meta->data, out))
    {
        out.occupied = true;
        out.corrupted = true;
        out.error = "missing or invalid metadata chunk";
        return out;
    }
    out.occupied = true;
    return out;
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
    if (!core::WriteFileAtomic(path, bytes, &error_out))
    {
        return psx::SnapshotError::InvalidPayload;
    }
    return psx::SnapshotError::Ok;
}

psx::SnapshotError ReadSaveSlotArchive(const std::filesystem::path& path,
                                       psx::SnapshotArchive& archive_out, std::string& error_out)
{
    error_out.clear();
    const core::MappedFile mapped = core::MappedFile::Open(path, /*sequential=*/true);
    std::optional<std::vector<std::uint8_t>> fallback;
    std::span<const std::uint8_t> data;
    if (mapped.IsOpen())
    {
        data = mapped.Bytes();
    }
    else
    {
        fallback = core::ReadFileBytes(path, &error_out);
        if (!fallback)
        {
            if (error_out.empty())
            {
                error_out = "save state file not found";
            }
            return psx::SnapshotError::TruncatedHeader;
        }
        data = *fallback;
    }
    const psx::SnapshotError err = psx::SnapshotArchive::Parse(data, archive_out);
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
    if (!ToLocalTime(static_cast<std::time_t>(timestamp_sec), tm_val))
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
