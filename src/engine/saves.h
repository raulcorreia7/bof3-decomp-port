#pragma once

#include "psx/snapshot.h"

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

namespace psx
{
class IVideo;
}

namespace engine
{
class DiskWorker;

inline constexpr int kSaveStateSlotCount = 10;
inline constexpr std::uint32_t kSaveThumbWidth = 160U;
inline constexpr std::uint32_t kSaveThumbHeight = 120U;
inline constexpr psx::ChunkId kChunkSlot = psx::MakeChunkId('S', 'L', 'O', 'T');

struct SnapshotSlotMeta
{
    std::uint32_t frame = 0;
    std::int64_t timestamp_sec = 0;
    std::uint32_t thumb_w = 0;
    std::uint32_t thumb_h = 0;
    std::span<const std::uint8_t> thumb_rgb;
};

struct SaveSlotSummary
{
    int slot = 0;
    bool occupied = false;
    bool corrupted = false;
    std::uint32_t frame = 0;
    std::int64_t timestamp_sec = 0;
    std::uint32_t thumb_w = 0;
    std::uint32_t thumb_h = 0;
    std::vector<std::uint8_t> thumb_rgb{};
    std::string error{};
};

[[nodiscard]] std::filesystem::path SaveStatePath(const std::filesystem::path& save_dir, int slot);

[[nodiscard]] std::filesystem::path SuspendStatePath(const std::filesystem::path& save_dir);

enum class SuspendStateStatus : std::uint8_t
{
    Missing,
    Present,
    Failed,
};

[[nodiscard]] SuspendStateStatus InspectSuspendState(const std::filesystem::path& path);

[[nodiscard]] std::filesystem::path AutoSaveStatePath(const std::filesystem::path& save_dir);

[[nodiscard]] std::vector<std::uint8_t> DownscaleRgb24(std::span<const std::uint8_t> src_rgb,
                                                       int src_w, int src_h, std::uint32_t dst_w,
                                                       std::uint32_t dst_h);

[[nodiscard]] SaveSlotSummary InspectSaveSlotFile(const std::filesystem::path& path, int slot);

[[nodiscard]] psx::SnapshotError AttachSlotMeta(std::span<const std::uint8_t> snapshot_bytes,
                                                const SnapshotSlotMeta& meta,
                                                std::vector<std::uint8_t>& out_bytes);

[[nodiscard]] bool PreviewSnapshotVisuals(std::span<const std::uint8_t> snapshot_bytes,
                                          psx::IVideo& video);

[[nodiscard]] bool WriteSnapshotBytes(const std::filesystem::path& path,
                                      std::vector<std::uint8_t> bytes, DiskWorker* worker = nullptr,
                                      std::string* error_out = nullptr);

[[nodiscard]] psx::SnapshotError WriteSaveSlotArchive(const std::filesystem::path& path,
                                                      const psx::SnapshotArchive& archive,
                                                      std::string& error_out);

[[nodiscard]] psx::SnapshotError ReadSaveSlotArchive(const std::filesystem::path& path,
                                                     psx::SnapshotArchive& archive_out,
                                                     std::string& error_out);

[[nodiscard]] bool DeleteSaveSlotFile(const std::filesystem::path& path);

[[nodiscard]] std::string FormatSlotTimestamp(std::int64_t timestamp_sec);

}
