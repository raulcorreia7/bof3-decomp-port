#pragma once

#include "engine/keybindings.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace engine
{

inline constexpr int kDefaultHangTimeoutSeconds = 20;
inline constexpr std::int64_t kDefaultSnapshotIntervalFrames = 300;
inline constexpr std::int64_t kReplayTrailingFrames = 60;

struct FlightRecorderConfig
{
    std::filesystem::path crash_root{};
    std::filesystem::path executable{};
    std::filesystem::path disc{};
    std::filesystem::path record_input_out{};
    int hang_timeout_seconds = kDefaultHangTimeoutSeconds;
    bool install_handlers = true;
    void (*on_hang_exit)(int status, const char* reason) = nullptr;
};

class FlightRecorder
{
public:
    static constexpr std::size_t kPathBufSize = 512U;
    static constexpr std::size_t kImagesBufSize = 2048U;
    static constexpr std::size_t kLogBufSize = std::size_t{64U} * 1024U;
    static constexpr std::size_t kReplayBufSize = 1536U;
    static constexpr std::size_t kInitialSpanCapacity = 16384U;

    FlightRecorder() = default;
    ~FlightRecorder();

    FlightRecorder(const FlightRecorder&) = delete;
    FlightRecorder& operator=(const FlightRecorder&) = delete;

    void Start(const FlightRecorderConfig& config);
    void Stop();

    void RecordVBlank(std::uint64_t vsync, std::uint16_t port1);
    void NoteFrame(std::int64_t frame) noexcept;
    void SetPaused(bool paused) noexcept;
    void SetLoadedImages(std::string_view summary) noexcept;

    [[nodiscard]] std::vector<std::uint8_t>& NextSnapshotBuffer() noexcept;
    void PublishSnapshot(std::uint64_t vsync, std::int64_t frame) noexcept;

    [[nodiscard]] std::string FormatInputScript() const;
    [[nodiscard]] bool WriteInputScript(const std::filesystem::path& path) const;

    std::string_view DumpFault(const char* reason, std::span<const std::uintptr_t> stack) noexcept;

    [[nodiscard]] std::string_view LastBundleDir() const noexcept;
    [[nodiscard]] std::size_t RecordedSpanCount() const noexcept;

    static FlightRecorder* Active() noexcept;

private:
    static void HandleCrashSignal(const char* reason, std::span<const std::uintptr_t> stack);
    void WatchdogLoop();

    void WriteInputFileRaw(const char* dir) const noexcept;
    void WriteSnapshotFileRaw(const char* dir) const noexcept;
    void WriteLogFileRaw(const char* dir) noexcept;
    void WriteBacktraceFileRaw(const char* dir, const char* reason,
                               std::span<const std::uintptr_t> stack) const noexcept;
    std::string_view FormatReplayCommandRaw(const char* dir) noexcept;
    static void WriteReplayFileRaw(const char* dir, std::string_view cmd) noexcept;
    void AnnounceFaultRaw(const char* reason, std::string_view dir,
                          std::string_view cmd) const noexcept;

    std::array<char, kPathBufSize> m_crash_root{};
    std::array<char, kPathBufSize> m_executable{};
    std::array<char, kPathBufSize> m_disc{};
    std::array<char, kPathBufSize> m_bundle_dir{};
    std::array<char, kReplayBufSize> m_replay_cmd{};
    std::array<char, kLogBufSize> m_log_scratch{};
    std::filesystem::path m_record_input_out;

    std::vector<RoutePress> m_spans;
    std::atomic<std::size_t> m_published_spans{0};
    bool m_has_open_span = false;
    RoutePress m_open_span{};
    std::atomic<bool> m_open_span_valid{false};
    RoutePress m_open_span_published{};

    std::array<std::vector<std::uint8_t>, 2> m_snap_bufs;
    std::array<std::uint64_t, 2> m_snap_vsyncs{};
    std::array<std::int64_t, 2> m_snap_frames{};
    std::atomic<int> m_snap_active{-1};

    std::array<std::array<char, kImagesBufSize>, 2> m_images_bufs{};
    std::atomic<int> m_images_active{0};

    std::atomic<std::uint64_t> m_last_vsync{0};
    std::atomic<std::int64_t> m_last_frame{0};
    std::atomic<bool> m_paused{false};
    std::atomic<bool> m_dumped{false};
    std::atomic<bool> m_stop_watchdog{false};

    int m_hang_timeout_seconds = 0;
    bool m_handlers_installed = false;
    void (*m_on_hang_exit)(int status, const char* reason) = nullptr;
    std::thread m_watchdog;
};

} // namespace engine
