#include "core/log.h"

#include "core/fs.h"
#include "core/raii.h"
#include "platform/platform.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <format>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>

namespace core
{
namespace
{
constexpr std::array<std::string_view, 4> kNames = {"error", "warn", "info", "debug"};
constexpr std::array<std::string_view, 4> kColors = {"\x1b[31m", "\x1b[33m", "", "\x1b[90m"};
constexpr std::string_view kReset = "\x1b[0m";
constexpr int kMillisecondsPerSecond = 1000;
constexpr std::size_t kTailRingBytes = std::size_t{64U} * 1024U;
constexpr std::size_t kQueueCapacity = 256U;
constexpr std::size_t kQueueMask = kQueueCapacity - 1U;
constexpr std::size_t kMaxCategoryBytes = 24U;
constexpr std::size_t kMaxMessageBytes = 512U;

std::array<char, kTailRingBytes> s_tail_ring{};
std::atomic<std::size_t> s_tail_written{0};

void AppendTailLine(std::string_view line) noexcept
{
    std::size_t pos = s_tail_written.load(std::memory_order_relaxed);
    for (const char ch : line)
    {
        s_tail_ring[pos % kTailRingBytes] = ch;
        ++pos;
    }
    s_tail_ring[pos % kTailRingBytes] = '\n';
    ++pos;
    s_tail_written.store(pos, std::memory_order_release);
}

struct LogSlot
{
    std::atomic<std::size_t> seq{0U};
    std::int64_t epoch_ms = 0;
    LogLevel level = LogLevel::Info;
    std::uint16_t cat_len = 0U;
    std::uint16_t msg_len = 0U;
    std::array<char, kMaxCategoryBytes> category{};
    std::array<char, kMaxMessageBytes> message{};
};

bool ColorWanted()
{
    if (!IsStderrTty())
    {
        return false;
    }
    const char* no_color = std::getenv("NO_COLOR");
    return no_color == nullptr || *no_color == '\0';
}

bool LocalTime(std::time_t seconds, std::tm& out)
{
#ifdef _WIN32
    return localtime_s(&out, &seconds) == 0;
#else
    return localtime_r(&seconds, &out) != nullptr;
#endif
}

std::int64_t NowEpochMs() noexcept
{
    const auto now = std::chrono::system_clock::now();
    return std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count();
}

std::string FormatStamp(std::int64_t epoch_ms)
{
    const auto seconds = static_cast<std::time_t>(epoch_ms / kMillisecondsPerSecond);
    const int millis = static_cast<int>(epoch_ms % kMillisecondsPerSecond);
    std::tm local{};
    if (!LocalTime(seconds, local))
    {
        return "00:00:00.000";
    }
    return std::format("{:02}:{:02}:{:02}.{:03}", local.tm_hour, local.tm_min, local.tm_sec,
                       millis < 0 ? 0 : millis);
}

std::string FormatLine(std::int64_t epoch_ms, LogLevel level, std::string_view category,
                       std::string_view message)
{
    std::string name(kNames[static_cast<std::size_t>(level)]);
    for (char& c : name)
    {
        c = static_cast<char>(c - ('a' - 'A'));
    }
    return std::format("{}  {:<5} {:<7} {}", FormatStamp(epoch_ms), name, category, message);
}

void FillSlot(LogSlot& slot, LogLevel level, std::string_view category,
              std::string_view message) noexcept
{
    slot.epoch_ms = NowEpochMs();
    slot.level = level;
    const std::size_t c_len = std::min(category.size(), kMaxCategoryBytes);
    const std::size_t m_len = std::min(message.size(), kMaxMessageBytes);
    slot.cat_len = static_cast<std::uint16_t>(c_len);
    slot.msg_len = static_cast<std::uint16_t>(m_len);
    if (c_len > 0U)
    {
        std::memcpy(slot.category.data(), category.data(), c_len);
    }
    if (m_len > 0U)
    {
        std::memcpy(slot.message.data(), message.data(), m_len);
    }
}

struct Sink
{
    std::array<LogSlot, kQueueCapacity> slots{};
    std::atomic<std::size_t> write_head{0U};
    std::atomic<std::size_t> read_tail{0U};
    std::atomic<std::uint64_t> dropped{0U};
    std::atomic<std::uint32_t> wake_epoch{0U};
    std::atomic<std::uint32_t> flush_req{0U};
    std::atomic<std::uint32_t> flush_ack{0U};
    std::atomic<bool> stopping{false};
    std::atomic<LogLevel> level{LogLevel::Info};
    std::atomic<bool> to_stderr{true};
    std::mutex file_lock;
    UniqueFile file;
    std::filesystem::path path;
    LogLevel last_level = LogLevel::Info;
    std::string last_category;
    std::string last_message;
    std::int64_t repeats = 0;
    std::thread writer;

    Sink();
    ~Sink();
    Sink(const Sink&) = delete;
    Sink& operator=(const Sink&) = delete;
    Sink(Sink&&) = delete;
    Sink& operator=(Sink&&) = delete;
};

void WriteFormattedLine(Sink& sink, LogLevel level, std::string_view line)
{
    AppendTailLine(line);
    {
        const std::scoped_lock guard(sink.file_lock);
        if (sink.file)
        {
            (void)std::fwrite(line.data(), 1U, line.size(), sink.file.get());
            (void)std::fputc('\n', sink.file.get());
            if (level == LogLevel::Error)
            {
                (void)std::fflush(sink.file.get());
            }
        }
    }
    if (sink.to_stderr.load(std::memory_order_relaxed))
    {
        static const bool s_color = ColorWanted();
        const std::string_view tint = s_color ? kColors[static_cast<std::size_t>(level)] : "";
        const std::string_view reset = s_color && !tint.empty() ? kReset : "";
        (void)std::fprintf(stderr, "%.*s%.*s%.*s\n", static_cast<int>(tint.size()), tint.data(),
                           static_cast<int>(line.size()), line.data(),
                           static_cast<int>(reset.size()), reset.data());
        if (level == LogLevel::Error)
        {
            (void)std::fflush(stderr);
        }
    }
}

void EmitRepeats(Sink& sink)
{
    if (sink.repeats > 0)
    {
        const std::string line =
            FormatLine(NowEpochMs(), sink.last_level, sink.last_category,
                       std::format("last message repeated {} times", sink.repeats));
        WriteFormattedLine(sink, sink.last_level, line);
        sink.repeats = 0;
    }
}

void EmitDropped(Sink& sink)
{
    const std::uint64_t lost = sink.dropped.exchange(0U, std::memory_order_relaxed);
    if (lost > 0U)
    {
        EmitRepeats(sink);
        const std::string line = FormatLine(NowEpochMs(), LogLevel::Warn, "log",
                                            std::format("dropped {} log messages", lost));
        WriteFormattedLine(sink, LogLevel::Warn, line);
    }
}

void ProcessEntry(Sink& sink, const LogSlot& slot)
{
    const std::string_view category(slot.category.data(), slot.cat_len);
    const std::string_view message(slot.message.data(), slot.msg_len);
    if (sink.last_level == slot.level && sink.last_category == category &&
        sink.last_message == message)
    {
        ++sink.repeats;
        return;
    }
    EmitRepeats(sink);
    sink.last_level = slot.level;
    sink.last_category.assign(category);
    sink.last_message.assign(message);
    WriteFormattedLine(sink, slot.level, FormatLine(slot.epoch_ms, slot.level, category, message));
}

bool DrainOne(Sink& sink)
{
    const std::size_t tail = sink.read_tail.load(std::memory_order_relaxed);
    LogSlot& slot = sink.slots[tail & kQueueMask];
    if (slot.seq.load(std::memory_order_acquire) != tail + 1U)
    {
        return false;
    }
    ProcessEntry(sink, slot);
    slot.seq.store(tail + kQueueCapacity, std::memory_order_release);
    sink.read_tail.store(tail + 1U, std::memory_order_release);
    return true;
}

void FlushOutputs(Sink& sink)
{
    EmitDropped(sink);
    EmitRepeats(sink);
    {
        const std::scoped_lock guard(sink.file_lock);
        if (sink.file)
        {
            (void)std::fflush(sink.file.get());
        }
    }
    if (sink.to_stderr.load(std::memory_order_relaxed))
    {
        (void)std::fflush(stderr);
    }
}

void WriterLoop(Sink& sink)
{
    for (;;)
    {
        const std::uint32_t seen_wake = sink.wake_epoch.load(std::memory_order_acquire);
        while (DrainOne(sink))
        {
        }
        EmitDropped(sink);
        const std::uint32_t req = sink.flush_req.load(std::memory_order_acquire);
        if (req != sink.flush_ack.load(std::memory_order_relaxed))
        {
            FlushOutputs(sink);
            sink.flush_ack.store(req, std::memory_order_release);
            sink.flush_ack.notify_all();
        }
        if (sink.stopping.load(std::memory_order_acquire) && !DrainOne(sink))
        {
            FlushOutputs(sink);
            return;
        }
        sink.wake_epoch.wait(seen_wake, std::memory_order_acquire);
    }
}

std::atomic<Sink*> s_active_sink{nullptr};

Sink::Sink()
{
    for (std::size_t i = 0U; i < kQueueCapacity; ++i)
    {
        slots[i].seq.store(i, std::memory_order_relaxed);
    }
    s_active_sink.store(this, std::memory_order_release);
    writer = std::thread([this]() { WriterLoop(*this); });
}

Sink::~Sink()
{
    s_active_sink.store(nullptr, std::memory_order_release);
    stopping.store(true, std::memory_order_release);
    wake_epoch.fetch_add(1U, std::memory_order_release);
    wake_epoch.notify_one();
    if (writer.joinable())
    {
        writer.join();
    }
}

std::size_t AppendSpanUnsafe(std::span<char> out, std::size_t written,
                             std::string_view text) noexcept
{
    if (written >= out.size() || text.empty())
    {
        return written;
    }
    const std::size_t n = std::min(text.size(), out.size() - written);
    std::memcpy(out.data() + written, text.data(), n);
    return written + n;
}

Sink& Instance()
{
    static Sink s_sink;
    return s_sink;
}

void RequestFlush(Sink& sink)
{
    const std::uint32_t target = sink.flush_req.fetch_add(1U, std::memory_order_release) + 1U;
    sink.wake_epoch.fetch_add(1U, std::memory_order_release);
    sink.wake_epoch.notify_one();
    std::uint32_t ack = sink.flush_ack.load(std::memory_order_acquire);
    while (ack != target)
    {
        sink.flush_ack.wait(ack, std::memory_order_acquire);
        ack = sink.flush_ack.load(std::memory_order_acquire);
    }
}

}

std::optional<Log::Level> Log::ParseLevel(std::string_view name)
{
    for (std::size_t i = 0U; i < kNames.size(); ++i)
    {
        if (name == kNames[i])
        {
            return static_cast<Level>(i);
        }
    }
    return std::nullopt;
}

Log::Level Log::Shift(Level level, int steps)
{
    const int last = static_cast<int>(kNames.size()) - 1;
    const int shifted = static_cast<int>(level) + steps;
    return static_cast<Level>(std::clamp(shifted, 0, last));
}

void Log::SetLevel(Level level)
{
    Instance().level.store(level, std::memory_order_relaxed);
}

Log::Level Log::GetLevel()
{
    return Instance().level.load(std::memory_order_relaxed);
}

void Log::SetStderr(bool on)
{
    Instance().to_stderr.store(on, std::memory_order_relaxed);
}

bool Log::Open(const std::filesystem::path& file)
{
    Close();
    std::error_code ec;
    if (file.has_parent_path())
    {
        std::filesystem::create_directories(file.parent_path(), ec);
    }
    std::filesystem::path previous = file;
    previous.replace_extension(".previous" + file.extension().string());
    if (std::filesystem::exists(file, ec))
    {
        std::filesystem::rename(file, previous, ec);
    }
    UniqueFile opened(OpenFile(file, "w"));
    if (!opened)
    {
        Warn("log", "cannot write the log file \"{}\"; logging to the terminal only",
             file.string());
        return false;
    }
    Sink& sink = Instance();
    RequestFlush(sink);
    const std::scoped_lock guard(sink.file_lock);
    sink.file = std::move(opened);
    sink.path = file;
    return true;
}

std::filesystem::path Log::Path()
{
    Sink& sink = Instance();
    const std::scoped_lock guard(sink.file_lock);
    return sink.file ? sink.path : std::filesystem::path{};
}

void Log::Flush()
{
    RequestFlush(Instance());
}

void Log::Close()
{
    Sink& sink = Instance();
    RequestFlush(sink);
    const std::scoped_lock guard(sink.file_lock);
    if (sink.file)
    {
        (void)std::fflush(sink.file.get());
        sink.file.reset();
    }
}

std::size_t Log::CopyTailUnsafe(std::span<char> out) noexcept
{
    const std::size_t total = s_tail_written.load(std::memory_order_acquire);
    const std::size_t available = std::min(total, kTailRingBytes);
    std::size_t count = std::min(available, out.size());
    if (count > 0U)
    {
        const std::size_t start = (total - count) % kTailRingBytes;
        const std::size_t first = std::min(count, kTailRingBytes - start);
        std::memcpy(out.data(), s_tail_ring.data() + start, first);
        if (count > first)
        {
            std::memcpy(out.data() + first, s_tail_ring.data(), count - first);
        }
    }
    const Sink* sink = s_active_sink.load(std::memory_order_acquire);
    if (sink == nullptr)
    {
        return count;
    }
    std::size_t idx = sink->read_tail.load(std::memory_order_acquire);
    for (std::size_t step = 0U; step < kQueueCapacity && count < out.size(); ++step, ++idx)
    {
        const LogSlot& slot = sink->slots[idx & kQueueMask];
        if (slot.seq.load(std::memory_order_acquire) != idx + 1U)
        {
            break;
        }
        const std::size_t c_len =
            std::min(static_cast<std::size_t>(slot.cat_len), kMaxCategoryBytes);
        const std::size_t m_len =
            std::min(static_cast<std::size_t>(slot.msg_len), kMaxMessageBytes);
        count = AppendSpanUnsafe(out, count, std::string_view(slot.category.data(), c_len));
        count = AppendSpanUnsafe(out, count, " ");
        count = AppendSpanUnsafe(out, count, std::string_view(slot.message.data(), m_len));
        count = AppendSpanUnsafe(out, count, "\n");
    }
    return count;
}

void Log::Write(Level level, std::string_view category, std::string_view message)
{
    Sink& sink = Instance();
    if (level > sink.level.load(std::memory_order_relaxed))
    {
        return;
    }
    std::size_t pos = sink.write_head.load(std::memory_order_relaxed);
    for (;;)
    {
        LogSlot& slot = sink.slots[pos & kQueueMask];
        const std::size_t seq = slot.seq.load(std::memory_order_acquire);
        const auto diff = static_cast<std::ptrdiff_t>(seq) - static_cast<std::ptrdiff_t>(pos);
        if (diff == 0)
        {
            if (sink.write_head.compare_exchange_weak(pos, pos + 1U, std::memory_order_relaxed))
            {
                FillSlot(slot, level, category, message);
                slot.seq.store(pos + 1U, std::memory_order_release);
                sink.wake_epoch.fetch_add(1U, std::memory_order_release);
                sink.wake_epoch.notify_one();
                return;
            }
        }
        else if (diff < 0)
        {
            sink.dropped.fetch_add(1U, std::memory_order_relaxed);
            return;
        }
        else
        {
            pos = sink.write_head.load(std::memory_order_relaxed);
        }
    }
}

}
