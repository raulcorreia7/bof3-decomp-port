#include "engine/crash.h"

#include "psx/pad_bits.h"

#include "core/fs.h"
#include "core/log.h"
#include "core/raii.h"
#include "engine/build_info.h"
#include "engine/keybindings.h"
#include "platform/platform.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

namespace engine
{
namespace
{

constexpr int kHangExitStatus = 2;
constexpr int kWatchdogPollMs = 100;
constexpr int kPollsPerSecond = 10;
constexpr std::size_t kHexPtrWidth = sizeof(std::uintptr_t) * 2U;
constexpr std::size_t kHexBase = 16U;
constexpr unsigned kHexShiftBits = 4U;
constexpr std::uint16_t kHexNibbleMask = 0xFU;
constexpr std::string_view kHexDigits = "0123456789abcdef";
constexpr std::size_t kSpanLineBufSize = 192U;
constexpr std::size_t kDecBufSize = 32U;
constexpr std::size_t kJoinPathBufSize = 640U;
constexpr std::size_t kBacktraceHeaderBufSize = 2048U;
constexpr std::string_view kSymbolsMarker = "\nSymbols:\n";

std::atomic<CCrashReporter*> s_active_recorder{nullptr};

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

    template <typename T> void PutNum(T value) noexcept
    {
        std::array<char, kDecBufSize> buf{};
        const auto [end, ec] = std::to_chars(buf.data(), buf.data() + buf.size(), value);
        if (ec == std::errc{})
        {
            Put(std::string_view(buf.data(), static_cast<std::size_t>(end - buf.data())));
        }
    }

    void PutInt(std::int64_t value) noexcept { PutNum(value); }

    void PutUint(std::uint64_t value) noexcept { PutNum(value); }

    void PutPress(const RoutePress& press) noexcept
    {
        Put("at ");
        PutInt(press.from);
        Put(" hold");
        for (std::size_t i = 0; i < kPadButtonCount; ++i)
        {
            const auto bit = psx::PadBit::FromPsyqMask(static_cast<std::uint16_t>(1U << i));
            if ((press.mask & bit) != 0U)
            {
                Put(" ");
                Put(PadButtonName(static_cast<PadButton>(i)));
            }
        }
        Put(" for ");
        PutInt(press.until - press.from);
        Put("\n");
    }

    void PutHexPtr(std::uintptr_t value) noexcept
    {
        Put("0x");
        std::array<char, kHexPtrWidth> hex{};
        for (std::size_t i = 0; i < kHexPtrWidth; ++i)
        {
            const unsigned shift = static_cast<unsigned>(kHexPtrWidth - 1U - i) * kHexShiftBits;
            hex[i] = kHexDigits[(value >> shift) & kHexNibbleMask];
        }
        Put(std::string_view(hex.data(), hex.size()));
    }

    void PutBool(bool value) noexcept { Put(value ? "true" : "false"); }

    [[nodiscard]] std::string_view View() const noexcept { return {data, len}; }
};

void WritePressLineRaw(int fd, const RoutePress& press) noexcept
{
    std::array<char, kSpanLineBufSize> buf{};
    FixedWriter out{.data = buf.data(), .cap = buf.size(), .len = 0U};
    out.PutPress(press);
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

void AppendSpeedValue(FixedWriter& w, bool unthrottled, bool ff_active, bool ff_uncapped,
                      std::uint32_t ff_speed) noexcept
{
    if (unthrottled)
    {
        w.Put("unthrottled");
        return;
    }
    if (ff_active)
    {
        if (ff_uncapped || ff_speed == 0U)
        {
            w.Put("ff max");
            return;
        }
        w.Put("ff ");
        w.PutUint(ff_speed);
        w.Put("x");
        return;
    }
    w.Put("1x (ff=");
    if (ff_speed == 0U)
    {
        w.Put("max)");
        return;
    }
    w.PutUint(ff_speed);
    w.Put("x)");
}

void AppendCheatsValue(FixedWriter& w, bool vanilla, bool no_enc, int exp_mult, int zenny_mult,
                       int drop_mult) noexcept
{
    if (vanilla)
    {
        w.Put("disabled (vanilla)");
        return;
    }
    if (!no_enc && exp_mult == 1 && zenny_mult == 1 && drop_mult == 1)
    {
        w.Put("none");
        return;
    }
    w.Put("no_encounters=");
    w.PutBool(no_enc);
    w.Put(", exp=");
    w.PutInt(exp_mult);
    w.Put("x, zenny=");
    w.PutInt(zenny_mult);
    w.Put("x, drop=");
    w.PutInt(drop_mult);
    w.Put("x");
}

struct ParsedBacktrace
{
    std::string build_id;
    std::uintptr_t module_base = 0U;
    std::string executable;
    std::vector<std::uintptr_t> stack;
    bool has_symbols = false;
    std::size_t symbols_pos = std::string::npos;
};

std::string_view TrimLineEnd(std::string_view line) noexcept
{
    while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t'))
    {
        line.remove_suffix(1U);
    }
    return line;
}

bool ParseHexUintPtr(std::string_view text, std::uintptr_t& out) noexcept
{
    text = TrimLineEnd(text);
    if (text.starts_with("0x") || text.starts_with("0X"))
    {
        text.remove_prefix(2U);
    }
    if (text.empty())
    {
        return false;
    }
    const auto [end, ec] =
        std::from_chars(text.data(), text.data() + text.size(), out, static_cast<int>(kHexBase));
    return ec == std::errc{} && end == text.data() + text.size();
}

void ParseBacktraceHeaderLine(std::string_view line, ParsedBacktrace& out)
{
    if (line.starts_with("build_id: "))
    {
        out.build_id = std::string(line.substr(std::string_view("build_id: ").size()));
    }
    else if (line.starts_with("module_base: "))
    {
        std::uintptr_t base = 0U;
        if (ParseHexUintPtr(line.substr(std::string_view("module_base: ").size()), base))
        {
            out.module_base = base;
        }
    }
    else if (line.starts_with("executable: "))
    {
        out.executable = std::string(line.substr(std::string_view("executable: ").size()));
    }
}

void ParseStackAddressLines(std::string_view text, std::vector<std::uintptr_t>& out)
{
    std::size_t pos = 0U;
    while (pos < text.size())
    {
        const std::size_t nl = text.find('\n', pos);
        const std::size_t end = (nl == std::string_view::npos) ? text.size() : nl;
        const std::string_view line = TrimLineEnd(text.substr(pos, end - pos));
        pos = (nl == std::string_view::npos) ? text.size() : (nl + 1U);
        if (line.empty())
        {
            break;
        }
        std::uintptr_t addr = 0U;
        if (ParseHexUintPtr(line, addr))
        {
            out.push_back(addr);
        }
    }
}

ParsedBacktrace ParseBacktraceText(std::string_view text)
{
    ParsedBacktrace out{};
    const std::size_t sym_pos = text.find(kSymbolsMarker);
    if (sym_pos != std::string_view::npos)
    {
        out.has_symbols = true;
        out.symbols_pos = sym_pos + 1U;
        text = text.substr(0U, sym_pos);
    }
    const std::size_t stack_pos = text.find("\nStack:\n");
    const std::string_view header =
        (stack_pos == std::string_view::npos) ? text : text.substr(0U, stack_pos);
    std::size_t pos = 0U;
    while (pos < header.size())
    {
        const std::size_t nl = header.find('\n', pos);
        const std::size_t end = (nl == std::string_view::npos) ? header.size() : nl;
        const std::string_view line = TrimLineEnd(header.substr(pos, end - pos));
        pos = (nl == std::string_view::npos) ? header.size() : (nl + 1U);
        ParseBacktraceHeaderLine(line, out);
    }
    if (stack_pos != std::string_view::npos)
    {
        ParseStackAddressLines(text.substr(stack_pos + std::string_view("\nStack:\n").size()),
                               out.stack);
    }
    return out;
}

std::string FormatSymbolizedSection(std::span<const core::SymbolizedFrame> frames)
{
    std::string out = "Symbols:\n";
    for (std::size_t i = 0; i < frames.size(); ++i)
    {
        const core::SymbolizedFrame& f = frames[i];
        if (f.resolved)
        {
            out += std::format("#{:02} {} + 0x{:x} [0x{:0{}x}]\n", i, f.symbol, f.offset, f.address,
                               kHexPtrWidth);
        }
        else
        {
            out += std::format("#{:02} [0x{:0{}x}]\n", i, f.address, kHexPtrWidth);
        }
    }
    return out;
}

std::filesystem::path ResolveBundleBacktracePath(const std::filesystem::path& path)
{
    std::error_code ec;
    if (std::filesystem::is_directory(path, ec))
    {
        return path / "backtrace.txt";
    }
    return path;
}

std::filesystem::path ResolveSymbolBinaryPath(const std::filesystem::path& binary_override,
                                              std::string_view recorded_exe)
{
    if (!binary_override.empty())
    {
        return binary_override;
    }
    std::error_code ec;
    if (!recorded_exe.empty() && std::filesystem::exists(std::filesystem::path(recorded_exe), ec))
    {
        return {recorded_exe};
    }
    const core::ProcessBinaryInfo self = core::ReadProcessBinaryInfo();
    return {self.executable_path};
}

void SetStatusOut(std::string* status_out, std::string_view msg)
{
    if (status_out != nullptr)
    {
        *status_out = msg;
    }
}

bool WriteSymbolizedBacktrace(const std::filesystem::path& bt_path, std::string text,
                              const ParsedBacktrace& parsed, const core::SymbolizeResult& res,
                              std::string* status_out)
{
    if (parsed.has_symbols)
    {
        text.resize(parsed.symbols_pos);
    }
    else if (!text.ends_with("\n\n"))
    {
        text += text.ends_with('\n') ? "\n" : "\n\n";
    }
    text += FormatSymbolizedSection(res.frames);
    const std::span<const std::uint8_t> out_bytes(
        reinterpret_cast<const std::uint8_t*>(text.data()), text.size());
    if (!core::WriteFileAtomic(bt_path, out_bytes, status_out))
    {
        return false;
    }
    SetStatusOut(status_out, "ok");
    return true;
}

bool CanAutoSymbolizePending(const std::filesystem::path& bt_path,
                             std::string_view expected_build_id)
{
    const std::optional<std::vector<std::uint8_t>> bytes = core::ReadFileBytes(bt_path);
    if (!bytes)
    {
        return false;
    }
    const std::string_view text(reinterpret_cast<const char*>(bytes->data()), bytes->size());
    bool build_id_matches = false;
    std::size_t pos = 0U;
    while (pos < text.size())
    {
        const std::size_t nl = text.find('\n', pos);
        const std::size_t end = (nl == std::string_view::npos) ? text.size() : nl;
        const std::string_view sv = TrimLineEnd(text.substr(pos, end - pos));
        pos = end + 1U;
        if (sv == "Symbols:")
        {
            return false;
        }
        if (sv.starts_with("build_id: "))
        {
            build_id_matches =
                (sv.substr(std::string_view("build_id: ").size()) == expected_build_id);
        }
    }
    return build_id_matches;
}

}

CCrashReporter::~CCrashReporter()
{
    Stop();
}

CCrashReporter* CCrashReporter::Active() noexcept
{
    return s_active_recorder.load(std::memory_order_acquire);
}

void CCrashReporter::HandleCrashSignal(const char* reason, std::span<const std::uintptr_t> stack)
{
    if (CCrashReporter* active = Active())
    {
        (void)active->DumpFault(reason, stack);
    }
}

void CCrashReporter::ResetState() noexcept
{
    m_dumped.store(false, std::memory_order_relaxed);
    m_stop_watchdog.store(false, std::memory_order_relaxed);
    m_paused.store(false, std::memory_order_relaxed);
    m_last_vsync.store(0U, std::memory_order_relaxed);
    m_last_frame.store(0, std::memory_order_relaxed);
    m_snap_active.store(-1, std::memory_order_relaxed);
    for (auto& buf : m_snap_bufs)
    {
        std::vector<std::uint8_t>().swap(buf);
    }
    m_images_active.store(0, std::memory_order_relaxed);
    m_images_bufs[0][0] = '\0';
    m_images_bufs[1][0] = '\0';
    m_bundle_dir[0] = '\0';
    m_span_write_index.store(0U, std::memory_order_relaxed);
    m_has_open_span = false;
    m_open_span_slot.store(-1, std::memory_order_relaxed);
}

void CCrashReporter::InitBinaryIdentity() noexcept
{
    const core::ProcessBinaryInfo bin = core::ReadProcessBinaryInfo();
    CopyTruncated(m_build_id, bin.build_id);
    CopyTruncated(m_binary_path, bin.executable_path.empty()
                                     ? std::string_view(m_executable.data())
                                     : std::string_view(bin.executable_path));
    m_module_base.store(bin.module_base, std::memory_order_release);
}

void CCrashReporter::Start(const CrashReporterConfig& config)
{
    Stop();
    ResetState();
    if (!config.crash_root.empty())
    {
        std::error_code ec;
        std::filesystem::create_directories(config.crash_root, ec);
    }
    CopyTruncated(m_crash_root, config.crash_root.string());
    CopyTruncated(m_executable,
                  config.executable.empty() ? std::string("bof3") : config.executable.string());
    CopyTruncated(m_disc, config.disc.string());
    CopyTruncated(m_backup_state, config.backup_state_path.string());
    m_record_input_out = config.record_input_out;
    m_hang_timeout_seconds = config.hang_timeout_seconds;
    m_capture_snapshots = config.capture_snapshots;
    m_on_hang_exit = config.on_hang_exit;
    m_on_hang_exit_user = config.on_hang_exit_user;
    SetRuntimeSettings(config.settings);
    InitBinaryIdentity();
    if (!config.crash_root.empty() && m_build_id[0] != '\0')
    {
        (void)SymbolizePendingCrashBundles(config.crash_root, m_build_id.data(),
                                           std::filesystem::path(m_binary_path.data()));
    }
    s_active_recorder.store(this, std::memory_order_release);
    core::RecordObservedThread();
    if (config.install_handlers)
    {
        core::InstallCrashHandlers(&CCrashReporter::HandleCrashSignal);
        m_handlers_installed = true;
    }
    if (m_hang_timeout_seconds > 0)
    {
        m_watchdog = std::thread(&CCrashReporter::WatchdogLoop, this);
    }
}

void CCrashReporter::Stop()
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
    CCrashReporter* expected = this;
    s_active_recorder.compare_exchange_strong(expected, nullptr, std::memory_order_acq_rel);
    if (!m_record_input_out.empty() && !m_dumped.load(std::memory_order_acquire))
    {
        (void)WriteInputScript(m_record_input_out);
        m_record_input_out.clear();
    }
    m_capture_snapshots = false;
    m_snap_active.store(-1, std::memory_order_release);
    for (auto& buf : m_snap_bufs)
    {
        std::vector<std::uint8_t>().swap(buf);
    }
    m_scratch_lease.Release();
}

void CCrashReporter::PushSpan(const RoutePress& span) noexcept
{
    const std::size_t write_idx = m_span_write_index.load(std::memory_order_relaxed);
    m_spans[write_idx % kSpanRingCapacity] = span;
    m_span_write_index.store(write_idx + 1U, std::memory_order_release);
}

void CCrashReporter::PublishOpenSpan(const RoutePress& span) noexcept
{
    const int cur = m_open_span_slot.load(std::memory_order_relaxed);
    const int next = (cur == 0) ? 1 : 0;
    m_open_span_bufs[static_cast<std::size_t>(next)] = span;
    m_open_span_slot.store(next, std::memory_order_release);
}

void CCrashReporter::RecordVBlank(std::uint64_t vsync, std::uint16_t port1)
{
    m_last_vsync.store(vsync + 1U, std::memory_order_release);
    const auto tick = static_cast<std::int64_t>(vsync);
    if (port1 == 0U)
    {
        if (m_has_open_span)
        {
            PushSpan(m_open_span);
            m_has_open_span = false;
            m_open_span_slot.store(-1, std::memory_order_release);
        }
        return;
    }
    if (m_has_open_span && m_open_span.mask == port1 && m_open_span.until == tick)
    {
        m_open_span.until = tick + 1;
        PublishOpenSpan(m_open_span);
        return;
    }
    if (m_has_open_span)
    {
        PushSpan(m_open_span);
    }
    m_open_span = RoutePress{.mask = port1, .from = tick, .until = tick + 1};
    m_has_open_span = true;
    PublishOpenSpan(m_open_span);
}

void CCrashReporter::NoteFrame(std::int64_t frame) noexcept
{
    m_last_frame.store(frame, std::memory_order_release);
}

void CCrashReporter::SetPaused(bool paused) noexcept
{
    m_paused.store(paused, std::memory_order_release);
}

void CCrashReporter::SetLoadedImages(std::string_view summary) noexcept
{
    const int next = 1 - m_images_active.load(std::memory_order_relaxed);
    CopyTruncated(m_images_bufs[static_cast<std::size_t>(next)], summary);
    m_images_active.store(next, std::memory_order_release);
}

void CCrashReporter::SetRuntimeSettings(const CrashRuntimeSettings& settings) noexcept
{
    m_internal_res.store(settings.internal_res, std::memory_order_relaxed);
    m_fast_cd_load.store(settings.fast_cd_load, std::memory_order_relaxed);
    m_vanilla.store(settings.vanilla, std::memory_order_relaxed);
    m_unthrottled.store(settings.unthrottled, std::memory_order_relaxed);
    m_ff_active.store(settings.fast_forward_active, std::memory_order_relaxed);
    m_ff_uncapped.store(settings.fast_forward_uncapped, std::memory_order_relaxed);
    m_ff_speed.store(settings.fast_forward_speed, std::memory_order_relaxed);
    m_cheat_no_encounters.store(settings.cheat_no_encounters, std::memory_order_relaxed);
    m_cheat_exp_mult.store(settings.cheat_exp_mult, std::memory_order_relaxed);
    m_cheat_zenny_mult.store(settings.cheat_zenny_mult, std::memory_order_relaxed);
    m_cheat_drop_mult.store(settings.cheat_drop_mult, std::memory_order_release);
}

std::vector<std::uint8_t>& CCrashReporter::NextSnapshotBuffer() noexcept
{
    m_scratch_lease.Acquire();
    const int active = m_snap_active.load(std::memory_order_relaxed);
    const std::size_t next = (active == 0) ? 1U : 0U;
    return m_snap_bufs[next];
}

void CCrashReporter::PublishSnapshot(std::uint64_t vsync, std::int64_t frame) noexcept
{
    const int active = m_snap_active.load(std::memory_order_relaxed);
    const int next = (active == 0) ? 1 : 0;
    m_snap_vsyncs[static_cast<std::size_t>(next)] = vsync;
    m_snap_frames[static_cast<std::size_t>(next)] = frame;
    m_snap_active.store(next, std::memory_order_release);
}

std::string CCrashReporter::FormatInputScript() const
{
    std::string out;
    const std::size_t total = m_span_write_index.load(std::memory_order_acquire);
    const std::size_t count = std::min(total, kSpanRingCapacity);
    const std::size_t start = total - count;
    std::array<char, kSpanLineBufSize> buf{};
    for (std::size_t i = 0; i < count; ++i)
    {
        const RoutePress& press = m_spans[(start + i) % kSpanRingCapacity];
        FixedWriter w{.data = buf.data(), .cap = buf.size(), .len = 0U};
        w.PutPress(press);
        out.append(w.View());
    }
    const int open_slot = m_open_span_slot.load(std::memory_order_acquire);
    if (open_slot == 0 || open_slot == 1)
    {
        const RoutePress& open = m_open_span_bufs[static_cast<std::size_t>(open_slot)];
        FixedWriter w{.data = buf.data(), .cap = buf.size(), .len = 0U};
        w.PutPress(open);
        out.append(w.View());
    }
    return out;
}

bool CCrashReporter::WriteInputScript(const std::filesystem::path& path) const
{
    if (!core::EnsureParentDir(path))
    {
        return false;
    }
    const core::UniqueFile out = core::OpenFile(path, "wb");
    if (!out)
    {
        return false;
    }
    const std::string text = FormatInputScript();
    return text.empty() || std::fwrite(text.data(), 1U, text.size(), out.get()) == text.size();
}

void CCrashReporter::WatchdogLoop()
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
                m_on_hang_exit(kHangExitStatus, "hang: no VBlank progress", m_on_hang_exit_user);
                return;
            }
            std::_Exit(kHangExitStatus);
        }
    }
}

namespace
{
template <typename Fn> void WithRawFile(const char* dir, const char* name, Fn&& write) noexcept
{
    std::array<char, kJoinPathBufSize> path{};
    JoinPathRaw(path, dir, name);
    const int fd = core::OpenWriteFileRaw(path.data());
    if (fd >= 0)
    {
        write(fd);
        core::CloseFileRaw(fd);
    }
}
} // namespace

void CCrashReporter::WriteInputFileRaw(const char* dir) const noexcept
{
    WithRawFile(dir, "input.txt",
                [this](int fd)
                {
                    const std::size_t total = m_span_write_index.load(std::memory_order_acquire);
                    const std::size_t count = std::min(total, kSpanRingCapacity);
                    const std::size_t start = total - count;
                    for (std::size_t i = 0; i < count; ++i)
                    {
                        WritePressLineRaw(fd, m_spans[(start + i) % kSpanRingCapacity]);
                    }
                    const int open_slot = m_open_span_slot.load(std::memory_order_acquire);
                    if (open_slot == 0 || open_slot == 1)
                    {
                        WritePressLineRaw(fd,
                                          m_open_span_bufs[static_cast<std::size_t>(open_slot)]);
                    }
                });
}

void CCrashReporter::WriteSnapshotFileRaw(const char* dir) const noexcept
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
    WithRawFile(
        dir, "snapshot.bin",
        [&buf](int fd)
        {
            core::WriteBytesRaw(
                fd, std::span<const char>(reinterpret_cast<const char*>(buf.data()), buf.size()));
        });
}

void CCrashReporter::WriteLogFileRaw(const char* dir) noexcept
{
    WithRawFile(dir, "log.txt",
                [this](int fd)
                {
                    const std::size_t bytes = core::Log::CopyTailUnsafe(m_log_scratch);
                    core::WriteBytesRaw(fd, std::span<const char>(m_log_scratch.data(), bytes));
                });
}

void CCrashReporter::FormatBacktraceHeaderRaw(char* buf, std::size_t cap, const char* reason,
                                              std::size_t& out_len) const noexcept
{
    FixedWriter w{.data = buf, .cap = cap, .len = 0U};
    const BuildInfo& build = GetBuildInfo();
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
    w.Put("\ncommit: ");
    w.Put(build.git_commit);
    w.Put("\nbuild_type: ");
    w.Put(build.build_type);
    w.Put("\ncompiler: ");
    w.Put(build.compiler);
    w.Put("\nbuild_id: ");
    w.Put(std::string_view(m_build_id.data()));
    w.Put("\nmodule_base: ");
    w.PutHexPtr(m_module_base.load(std::memory_order_acquire));
    w.Put("\nexecutable: ");
    w.Put(std::string_view(m_binary_path.data()));
    w.Put("\ninternal_res: ");
    w.PutUint(m_internal_res.load(std::memory_order_relaxed));
    w.Put("x\nfast_cd_load: ");
    w.PutBool(m_fast_cd_load.load(std::memory_order_relaxed));
    w.Put("\nspeed: ");
    AppendSpeedValue(w, m_unthrottled.load(std::memory_order_relaxed),
                     m_ff_active.load(std::memory_order_relaxed),
                     m_ff_uncapped.load(std::memory_order_relaxed),
                     m_ff_speed.load(std::memory_order_relaxed));
    w.Put("\ncheats: ");
    AppendCheatsValue(w, m_vanilla.load(std::memory_order_relaxed),
                      m_cheat_no_encounters.load(std::memory_order_relaxed),
                      m_cheat_exp_mult.load(std::memory_order_relaxed),
                      m_cheat_zenny_mult.load(std::memory_order_relaxed),
                      m_cheat_drop_mult.load(std::memory_order_relaxed));
    w.Put("\nvanilla: ");
    w.PutBool(m_vanilla.load(std::memory_order_relaxed));
    w.Put("\nimages: ");
    out_len = w.len;
}

void CCrashReporter::WriteBacktraceFileRaw(const char* dir, const char* reason,
                                           std::span<const std::uintptr_t> stack) const noexcept
{
    WithRawFile(dir, "backtrace.txt",
                [this, reason, stack](int fd)
                {
                    std::array<char, kBacktraceHeaderBufSize> hdr{};
                    std::size_t hdr_len = 0U;
                    FormatBacktraceHeaderRaw(hdr.data(), hdr.size(), reason, hdr_len);
                    core::WriteTextRaw(fd, std::string_view(hdr.data(), hdr_len));
                    const auto& imgs =
                        m_images_bufs[static_cast<std::size_t>(m_images_active.load())];
                    core::WriteTextRaw(fd, std::string_view(imgs.data()));
                    core::WriteTextRaw(fd, "\n\nStack:\n");
                    core::WriteStackTraceRaw(fd, stack);
                });
}

std::string_view CCrashReporter::FormatReplayCommandRaw(const char* dir) noexcept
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

void CCrashReporter::WriteReplayFileRaw(const char* dir, std::string_view cmd) const noexcept
{
    WithRawFile(dir, "replay.txt",
                [this, cmd](int fd)
                {
                    core::WriteTextRaw(fd, cmd);
                    core::WriteTextRaw(fd, "\n");
                    if (m_backup_state[0] != '\0')
                    {
                        core::WriteTextRaw(fd, "backup_state: ");
                        core::WriteTextRaw(fd, std::string_view(m_backup_state.data()));
                        core::WriteTextRaw(fd, "\n");
                    }
                });
}

void CCrashReporter::AnnounceFaultRaw(const char* reason, std::string_view dir,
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

std::string_view CCrashReporter::DumpFault(const char* reason,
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

std::string_view CCrashReporter::LastBundleDir() const noexcept
{
    return {m_bundle_dir.data()};
}

std::size_t CCrashReporter::RecordedSpanCount() const noexcept
{
    const std::size_t total = m_span_write_index.load(std::memory_order_acquire);
    const std::size_t closed = std::min(total, kSpanRingCapacity);
    const int open_slot = m_open_span_slot.load(std::memory_order_acquire);
    return closed + ((open_slot == 0 || open_slot == 1) ? 1U : 0U);
}

bool SymbolizeCrashBundle(const std::filesystem::path& bundle_or_backtrace,
                          const std::filesystem::path& binary_override, std::string* status_out)
{
    const std::filesystem::path bt_path = ResolveBundleBacktracePath(bundle_or_backtrace);
    const std::optional<std::vector<std::uint8_t>> bytes = core::ReadFileBytes(bt_path, status_out);
    if (!bytes)
    {
        return false;
    }
    std::string text(reinterpret_cast<const char*>(bytes->data()), bytes->size());
    const ParsedBacktrace parsed = ParseBacktraceText(text);
    if (parsed.has_symbols && binary_override.empty())
    {
        SetStatusOut(status_out, "already symbolized");
        return true;
    }
    if (parsed.stack.empty())
    {
        SetStatusOut(status_out, "no stack addresses in backtrace.txt");
        return false;
    }
    const std::filesystem::path binary =
        ResolveSymbolBinaryPath(binary_override, parsed.executable);
    const core::SymbolizeResult res =
        core::SymbolizeAddressesPlatform(binary, parsed.build_id, parsed.module_base, parsed.stack);
    if (!res.supported || !res.ok)
    {
        SetStatusOut(status_out, res.status);
        return false;
    }
    return WriteSymbolizedBacktrace(bt_path, std::move(text), parsed, res, status_out);
}

std::size_t SymbolizePendingCrashBundles(const std::filesystem::path& crash_root,
                                         std::string_view expected_build_id,
                                         const std::filesystem::path& binary_path)
{
    if (crash_root.empty() || expected_build_id.empty())
    {
        return 0U;
    }
    std::error_code ec;
    std::size_t decoded = 0U;
    for (const auto& entry : std::filesystem::directory_iterator(crash_root, ec))
    {
        if (!entry.is_directory(ec))
        {
            continue;
        }
        const std::string name = entry.path().filename().string();
        if (!name.starts_with("crash-"))
        {
            continue;
        }
        const std::filesystem::path bt_path = entry.path() / "backtrace.txt";
        if (!CanAutoSymbolizePending(bt_path, expected_build_id))
        {
            continue;
        }
        if (SymbolizeCrashBundle(entry.path(), binary_path, nullptr))
        {
            ++decoded;
        }
    }
    return decoded;
}

}
