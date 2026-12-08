#include "engine/flight_recorder.h"

#include "core/log.h"
#include "core/platform.h"
#include "engine/keybindings.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <ios>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <vector>

namespace engine
{
namespace
{

constexpr int kHangExitStatus = 2;
constexpr int kWatchdogPollMs = 100;
constexpr int kPollsPerSecond = 10;
constexpr std::size_t kHexMaskWidth = 4U;
constexpr unsigned kHexShiftBits = 4U;
constexpr std::uint16_t kHexNibbleMask = 0xFU;
constexpr std::string_view kHexDigits = "0123456789abcdef";
constexpr std::size_t kSpanLineBufSize = 64U;
constexpr std::size_t kDecBufSize = 32U;
constexpr std::size_t kJoinPathBufSize = 640U;

std::atomic<FlightRecorder*> s_active_recorder{nullptr};

void CopyTruncated(std::span<char> dst, std::string_view src) noexcept
{
    if (dst.empty())
    {
        return;
    }
    const std::size_t count = std::min(src.size(), dst.size() - 1U);
    if (count > 0U)
    {
        std::memcpy(dst.data(), src.data(), count);
    }
    dst[count] = '\0';
}

struct FixedWriter
{
    char* data = nullptr;
    std::size_t cap = 0U;
    std::size_t len = 0U;

    void Put(std::string_view text) noexcept
    {
        if (cap == 0U || len + 1U >= cap)
        {
            return;
        }
        const std::size_t avail = cap - 1U - len;
        const std::size_t count = std::min(text.size(), avail);
        if (count > 0U)
        {
            std::memcpy(data + len, text.data(), count);
            len += count;
        }
        data[len] = '\0';
    }

    void PutInt(std::int64_t value) noexcept
    {
        std::array<char, kDecBufSize> buf{};
        const auto [end, ec] = std::to_chars(buf.data(), buf.data() + buf.size(), value);
        if (ec == std::errc{})
        {
            Put(std::string_view(buf.data(), static_cast<std::size_t>(end - buf.data())));
        }
    }

    void PutUint(std::uint64_t value) noexcept
    {
        std::array<char, kDecBufSize> buf{};
        const auto [end, ec] = std::to_chars(buf.data(), buf.data() + buf.size(), value);
        if (ec == std::errc{})
        {
            Put(std::string_view(buf.data(), static_cast<std::size_t>(end - buf.data())));
        }
    }

    void PutHex16(std::uint16_t value) noexcept
    {
        std::array<char, kHexMaskWidth> hex{};
        for (std::size_t i = 0; i < kHexMaskWidth; ++i)
        {
            const unsigned shift = static_cast<unsigned>(kHexMaskWidth - 1U - i) * kHexShiftBits;
            hex[i] = kHexDigits[(value >> shift) & kHexNibbleMask];
        }
        Put(std::string_view(hex.data(), hex.size()));
    }

    [[nodiscard]] std::string_view View() const noexcept { return {data, len}; }
};

void WritePressLineRaw(int fd, const RoutePress& press) noexcept
{
    std::array<char, kSpanLineBufSize> buf{};
    FixedWriter out{.data = buf.data(), .cap = buf.size(), .len = 0U};
    out.PutHex16(press.mask);
    out.Put("@");
    out.PutInt(press.from);
    out.Put("-");
    out.PutInt(press.until);
    out.Put("\n");
    core::WriteTextRaw(fd, out.View());
}

void JoinPathRaw(std::span<char> out, std::string_view dir, std::string_view file) noexcept
{
    FixedWriter w{.data = out.data(), .cap = out.size(), .len = 0U};
    w.Put(dir);
    if (!dir.empty() && dir.back() != '/' && dir.back() != '\\')
    {
        w.Put("/");
    }
    w.Put(file);
}

void FormatBundleDirRaw(std::span<char> out, std::string_view root, std::string_view reason,
                        std::int64_t frame, std::uint64_t vsync) noexcept
{
    FixedWriter w{.data = out.data(), .cap = out.size(), .len = 0U};
    if (!root.empty())
    {
        w.Put(root);
        if (root.back() != '/' && root.back() != '\\')
        {
            w.Put("/");
        }
    }
    w.Put("crash-");
    w.Put(reason.empty() ? "fault" : reason);
    w.Put("-f");
    w.PutInt(frame);
    w.Put("-v");
    w.PutUint(vsync);
}

} // namespace

FlightRecorder::~FlightRecorder()
{
    Stop();
}

FlightRecorder* FlightRecorder::Active() noexcept
{
    return s_active_recorder.load(std::memory_order_acquire);
}

void FlightRecorder::HandleCrashSignal(const char* reason, std::span<const std::uintptr_t> stack)
{
    if (FlightRecorder* active = Active())
    {
        (void)active->DumpFault(reason, stack);
    }
}

void FlightRecorder::Start(const FlightRecorderConfig& config)
{
    Stop();
    m_dumped.store(false, std::memory_order_relaxed);
    m_stop_watchdog.store(false, std::memory_order_relaxed);
    m_paused.store(false, std::memory_order_relaxed);
    m_last_vsync.store(0U, std::memory_order_relaxed);
    m_last_frame.store(0, std::memory_order_relaxed);
    m_snap_active.store(-1, std::memory_order_relaxed);
    m_images_active.store(0, std::memory_order_relaxed);
    m_images_bufs[0][0] = '\0';
    m_images_bufs[1][0] = '\0';
    m_bundle_dir[0] = '\0';
    m_spans.clear();
    m_spans.reserve(kInitialSpanCapacity);
    m_published_spans.store(0U, std::memory_order_relaxed);
    m_has_open_span = false;
    m_open_span_valid.store(false, std::memory_order_relaxed);

    if (!config.crash_root.empty())
    {
        std::error_code ec;
        std::filesystem::create_directories(config.crash_root, ec);
    }
    CopyTruncated(m_crash_root, config.crash_root.string());
    CopyTruncated(m_executable,
                  config.executable.empty() ? std::string("bof3") : config.executable.string());
    CopyTruncated(m_disc, config.disc.string());
    m_record_input_out = config.record_input_out;
    m_hang_timeout_seconds = config.hang_timeout_seconds;
    m_on_hang_exit = config.on_hang_exit;

    s_active_recorder.store(this, std::memory_order_release);
    core::RecordObservedThread();
    if (config.install_handlers)
    {
        core::InstallCrashHandlers(&FlightRecorder::HandleCrashSignal);
        m_handlers_installed = true;
    }
    if (m_hang_timeout_seconds > 0)
    {
        m_watchdog = std::thread(&FlightRecorder::WatchdogLoop, this);
    }
}

void FlightRecorder::Stop()
{
    m_stop_watchdog.store(true, std::memory_order_release);
    if (m_watchdog.joinable())
    {
        if (m_watchdog.get_id() == std::this_thread::get_id())
        {
            m_watchdog.detach();
        }
        else
        {
            m_watchdog.join();
        }
    }
    if (m_handlers_installed)
    {
        core::UninstallCrashHandlers();
        m_handlers_installed = false;
    }
    FlightRecorder* expected = this;
    s_active_recorder.compare_exchange_strong(expected, nullptr, std::memory_order_acq_rel);
    if (!m_record_input_out.empty() && !m_dumped.load(std::memory_order_acquire))
    {
        (void)WriteInputScript(m_record_input_out);
        m_record_input_out.clear();
    }
}

void FlightRecorder::RecordVBlank(std::uint64_t vsync, std::uint16_t port1)
{
    m_last_vsync.store(vsync + 1U, std::memory_order_release);
    const auto tick = static_cast<std::int64_t>(vsync);
    if (port1 == 0U)
    {
        if (m_has_open_span)
        {
            m_spans.push_back(m_open_span);
            m_published_spans.store(m_spans.size(), std::memory_order_release);
            m_has_open_span = false;
            m_open_span_valid.store(false, std::memory_order_release);
        }
        return;
    }
    if (m_has_open_span && m_open_span.mask == port1 && m_open_span.until == tick)
    {
        m_open_span.until = tick + 1;
        m_open_span_published = m_open_span;
        return;
    }
    if (m_has_open_span)
    {
        m_spans.push_back(m_open_span);
        m_published_spans.store(m_spans.size(), std::memory_order_release);
    }
    m_open_span = RoutePress{.mask = port1, .from = tick, .until = tick + 1};
    m_open_span_published = m_open_span;
    m_has_open_span = true;
    m_open_span_valid.store(true, std::memory_order_release);
}

void FlightRecorder::NoteFrame(std::int64_t frame) noexcept
{
    m_last_frame.store(frame, std::memory_order_release);
}

void FlightRecorder::SetPaused(bool paused) noexcept
{
    m_paused.store(paused, std::memory_order_release);
}

void FlightRecorder::SetLoadedImages(std::string_view summary) noexcept
{
    const int next = 1 - m_images_active.load(std::memory_order_relaxed);
    CopyTruncated(m_images_bufs[static_cast<std::size_t>(next)], summary);
    m_images_active.store(next, std::memory_order_release);
}

std::vector<std::uint8_t>& FlightRecorder::NextSnapshotBuffer() noexcept
{
    const int active = m_snap_active.load(std::memory_order_relaxed);
    const std::size_t next = (active == 0) ? 1U : 0U;
    return m_snap_bufs[next];
}

void FlightRecorder::PublishSnapshot(std::uint64_t vsync, std::int64_t frame) noexcept
{
    const int active = m_snap_active.load(std::memory_order_relaxed);
    const int next = (active == 0) ? 1 : 0;
    m_snap_vsyncs[static_cast<std::size_t>(next)] = vsync;
    m_snap_frames[static_cast<std::size_t>(next)] = frame;
    m_snap_active.store(next, std::memory_order_release);
}

std::string FlightRecorder::FormatInputScript() const
{
    std::string out = "# clock: vsync\n";
    const std::size_t count = m_published_spans.load(std::memory_order_acquire);
    std::array<char, kSpanLineBufSize> buf{};
    for (std::size_t i = 0; i < count; ++i)
    {
        FixedWriter w{.data = buf.data(), .cap = buf.size(), .len = 0U};
        w.PutHex16(m_spans[i].mask);
        w.Put("@");
        w.PutInt(m_spans[i].from);
        w.Put("-");
        w.PutInt(m_spans[i].until);
        w.Put("\n");
        out.append(w.View());
    }
    if (m_open_span_valid.load(std::memory_order_acquire))
    {
        FixedWriter w{.data = buf.data(), .cap = buf.size(), .len = 0U};
        w.PutHex16(m_open_span_published.mask);
        w.Put("@");
        w.PutInt(m_open_span_published.from);
        w.Put("-");
        w.PutInt(m_open_span_published.until);
        w.Put("\n");
        out.append(w.View());
    }
    return out;
}

bool FlightRecorder::WriteInputScript(const std::filesystem::path& path) const
{
    std::error_code ec;
    if (path.has_parent_path())
    {
        std::filesystem::create_directories(path.parent_path(), ec);
    }
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out.is_open())
    {
        return false;
    }
    const std::string text = FormatInputScript();
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    return out.good();
}

void FlightRecorder::WatchdogLoop()
{
    std::uint64_t seen = m_last_vsync.load(std::memory_order_acquire);
    int still_polls = 0;
    const int limit_polls = m_hang_timeout_seconds * kPollsPerSecond;
    while (!m_stop_watchdog.load(std::memory_order_acquire))
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(kWatchdogPollMs));
        if (m_stop_watchdog.load(std::memory_order_acquire))
        {
            return;
        }
        if (m_paused.load(std::memory_order_acquire))
        {
            still_polls = 0;
            seen = m_last_vsync.load(std::memory_order_acquire);
            continue;
        }
        const std::uint64_t now = m_last_vsync.load(std::memory_order_acquire);
        still_polls = (now == seen) ? still_polls + 1 : 0;
        seen = now;
        if (still_polls >= limit_polls)
        {
            const auto stack = core::SampleObservedThreadStack();
            (void)DumpFault("hang", stack);
            if (m_on_hang_exit != nullptr)
            {
                m_on_hang_exit(kHangExitStatus, "hang: no VBlank progress");
                return;
            }
            std::_Exit(kHangExitStatus);
        }
    }
}

void FlightRecorder::WriteInputFileRaw(const char* dir) const noexcept
{
    std::array<char, kJoinPathBufSize> path{};
    JoinPathRaw(path, dir, "input.txt");
    const int fd = core::OpenWriteFileRaw(path.data());
    if (fd < 0)
    {
        return;
    }
    core::WriteTextRaw(fd, "# clock: vsync\n");
    const std::size_t count = m_published_spans.load(std::memory_order_acquire);
    for (std::size_t i = 0; i < count; ++i)
    {
        WritePressLineRaw(fd, m_spans[i]);
    }
    if (m_open_span_valid.load(std::memory_order_acquire))
    {
        WritePressLineRaw(fd, m_open_span_published);
    }
    core::CloseFileRaw(fd);
}

void FlightRecorder::WriteSnapshotFileRaw(const char* dir) const noexcept
{
    const int slot = m_snap_active.load(std::memory_order_acquire);
    if (slot < 0 || slot > 1)
    {
        return;
    }
    const auto& buf = m_snap_bufs[static_cast<std::size_t>(slot)];
    if (buf.empty())
    {
        return;
    }
    std::array<char, kJoinPathBufSize> path{};
    JoinPathRaw(path, dir, "snapshot.bin");
    const int fd = core::OpenWriteFileRaw(path.data());
    if (fd < 0)
    {
        return;
    }
    core::WriteBytesRaw(
        fd, std::span<const char>(reinterpret_cast<const char*>(buf.data()), buf.size()));
    core::CloseFileRaw(fd);
}

void FlightRecorder::WriteLogFileRaw(const char* dir) noexcept
{
    std::array<char, kJoinPathBufSize> path{};
    JoinPathRaw(path, dir, "log.txt");
    const int fd = core::OpenWriteFileRaw(path.data());
    if (fd < 0)
    {
        return;
    }
    const std::size_t bytes = core::Log::CopyTailUnsafe(m_log_scratch);
    core::WriteBytesRaw(fd, std::span<const char>(m_log_scratch.data(), bytes));
    core::CloseFileRaw(fd);
}

void FlightRecorder::WriteBacktraceFileRaw(const char* dir, const char* reason,
                                           std::span<const std::uintptr_t> stack) const noexcept
{
    std::array<char, kJoinPathBufSize> path{};
    JoinPathRaw(path, dir, "backtrace.txt");
    const int fd = core::OpenWriteFileRaw(path.data());
    if (fd < 0)
    {
        return;
    }
    std::array<char, kPathBufSize> hdr{};
    FixedWriter w{.data = hdr.data(), .cap = hdr.size(), .len = 0U};
    w.Put("reason: ");
    w.Put(reason != nullptr ? reason : "fault");
    w.Put("\nframe: ");
    w.PutInt(m_last_frame.load(std::memory_order_acquire));
    w.Put("\nvsync: ");
    w.PutUint(m_last_vsync.load(std::memory_order_acquire));
    const int snap_slot = m_snap_active.load(std::memory_order_acquire);
    if (snap_slot == 0 || snap_slot == 1)
    {
        w.Put("\nsnapshot_frame: ");
        w.PutInt(m_snap_frames[static_cast<std::size_t>(snap_slot)]);
        w.Put("\nsnapshot_vsync: ");
        w.PutUint(m_snap_vsyncs[static_cast<std::size_t>(snap_slot)]);
    }
    w.Put("\nimages: ");
    core::WriteTextRaw(fd, w.View());
    const auto& imgs = m_images_bufs[static_cast<std::size_t>(m_images_active.load())];
    core::WriteTextRaw(fd, std::string_view(imgs.data()));
    core::WriteTextRaw(fd, "\n\nStack:\n");
    core::WriteStackTraceRaw(fd, stack);
    core::CloseFileRaw(fd);
}

std::string_view FlightRecorder::FormatReplayCommandRaw(const char* dir) noexcept
{
    FixedWriter cmd{.data = m_replay_cmd.data(), .cap = m_replay_cmd.size(), .len = 0U};
    cmd.Put(std::string_view(m_executable.data()));
    if (m_disc[0] != '\0')
    {
        cmd.Put(" --disc \"");
        cmd.Put(std::string_view(m_disc.data()));
        cmd.Put("\"");
    }
    cmd.Put(" --headless --input \"");
    cmd.Put(dir);
    cmd.Put("/input.txt\" --frames ");
    cmd.PutInt(m_last_frame.load(std::memory_order_acquire) + kReplayTrailingFrames);
    return cmd.View();
}

void FlightRecorder::WriteReplayFileRaw(const char* dir, std::string_view cmd) noexcept
{
    std::array<char, kJoinPathBufSize> path{};
    JoinPathRaw(path, dir, "replay.txt");
    const int fd = core::OpenWriteFileRaw(path.data());
    if (fd < 0)
    {
        return;
    }
    core::WriteTextRaw(fd, cmd);
    core::WriteTextRaw(fd, "\n");
    core::CloseFileRaw(fd);
}

void FlightRecorder::AnnounceFaultRaw(const char* reason, std::string_view dir,
                                      std::string_view cmd) const noexcept
{
    std::array<char, kReplayBufSize> msg{};
    FixedWriter w{.data = msg.data(), .cap = msg.size(), .len = 0U};
    w.Put("\n[flight-recorder] fault (");
    w.Put(reason != nullptr ? reason : "fault");
    w.Put(") at frame ");
    w.PutInt(m_last_frame.load(std::memory_order_acquire));
    w.Put(" (vsync ");
    w.PutUint(m_last_vsync.load(std::memory_order_acquire));
    w.Put(")\n[flight-recorder] bundle: ");
    w.Put(dir);
    w.Put("\n[flight-recorder] replay: ");
    w.Put(cmd);
    w.Put("\n");
    core::WriteStderrRaw(w.View());
}

std::string_view FlightRecorder::DumpFault(const char* reason,
                                           std::span<const std::uintptr_t> stack) noexcept
{
    if (m_dumped.exchange(true, std::memory_order_acq_rel))
    {
        return LastBundleDir();
    }
    const std::string_view root(m_crash_root.data());
    const std::string_view why = reason != nullptr ? std::string_view(reason) : "fault";
    FormatBundleDirRaw(m_bundle_dir, root, why, m_last_frame.load(std::memory_order_acquire),
                       m_last_vsync.load(std::memory_order_acquire));
    (void)core::MakeDirectoryRaw(m_bundle_dir.data());
    WriteInputFileRaw(m_bundle_dir.data());
    WriteSnapshotFileRaw(m_bundle_dir.data());
    WriteLogFileRaw(m_bundle_dir.data());
    WriteBacktraceFileRaw(m_bundle_dir.data(), reason, stack);
    const std::string_view cmd = FormatReplayCommandRaw(m_bundle_dir.data());
    WriteReplayFileRaw(m_bundle_dir.data(), cmd);
    AnnounceFaultRaw(reason, LastBundleDir(), cmd);
    return LastBundleDir();
}

std::string_view FlightRecorder::LastBundleDir() const noexcept
{
    return {m_bundle_dir.data()};
}

std::size_t FlightRecorder::RecordedSpanCount() const noexcept
{
    return m_published_spans.load(std::memory_order_acquire) +
           (m_open_span_valid.load(std::memory_order_acquire) ? 1U : 0U);
}

} // namespace engine
