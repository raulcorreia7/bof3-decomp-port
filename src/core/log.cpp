#include "core/log.h"

#include "core/fs.h"
#include "core/platform.h"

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

namespace core
{
namespace
{
constexpr std::array<std::string_view, 4> kNames = {"error", "warn", "info", "debug"};
constexpr std::array<std::string_view, 4> kColors = {"\x1b[31m", "\x1b[33m", "", "\x1b[90m"};
constexpr std::string_view kReset = "\x1b[0m";
constexpr int kMillisecondsPerSecond = 1000;
constexpr std::size_t kTailRingBytes = std::size_t{64U} * 1024U;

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

struct Sink
{
    std::mutex lock;
    std::atomic<LogLevel> level = LogLevel::Info;
    std::FILE* file = nullptr;
    std::filesystem::path path;
    bool to_stderr = true;
    LogLevel last_level = LogLevel::Info;
    std::string last_category;
    std::string last_message;
    std::int64_t repeats = 0;
};

Sink& Instance()
{
    static Sink s_sink;
    return s_sink;
}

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

std::string Stamp()
{
    const auto now = std::chrono::system_clock::now();
    const auto since_epoch =
        std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch());
    const std::time_t seconds = std::chrono::system_clock::to_time_t(now);
    std::tm local{};
    if (!LocalTime(seconds, local))
    {
        return "00:00:00.000";
    }
    return std::format("{:02}:{:02}:{:02}.{:03}", local.tm_hour, local.tm_min, local.tm_sec,
                       static_cast<int>(since_epoch.count() % kMillisecondsPerSecond));
}

std::string Line(LogLevel level, std::string_view category, std::string_view message)
{
    std::string name(kNames[static_cast<std::size_t>(level)]);
    for (char& c : name)
    {
        c = static_cast<char>(c - ('a' - 'A'));
    }
    return std::format("{}  {:<5} {:<7} {}", Stamp(), name, category, message);
}

void Emit(Sink& sink, LogLevel level, std::string_view category, std::string_view message)
{
    const std::string line = Line(level, category, message);
    AppendTailLine(line);
    if (sink.file != nullptr)
    {
        std::fprintf(sink.file, "%s\n", line.c_str());
        std::fflush(sink.file);
    }
    if (sink.to_stderr)
    {
        static const bool s_color = ColorWanted();
        const std::string_view tint = s_color ? kColors[static_cast<std::size_t>(level)] : "";
        const std::string_view reset = s_color && !tint.empty() ? kReset : "";
        std::fprintf(stderr, "%.*s%s%.*s\n", static_cast<int>(tint.size()), tint.data(),
                     line.c_str(), static_cast<int>(reset.size()), reset.data());
        std::fflush(stderr);
    }
}

void EmitRepeats(Sink& sink)
{
    if (sink.repeats > 0)
    {
        Emit(sink, sink.last_level, sink.last_category,
             std::format("last message repeated {} times", sink.repeats));
        sink.repeats = 0;
    }
}

}

std::optional<Log::Level> Log::ParseLevel(std::string_view name)
{
    for (std::size_t i = 0; i < kNames.size(); ++i)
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
    Instance().level = level;
}

Log::Level Log::GetLevel()
{
    return Instance().level;
}

void Log::SetStderr(bool on)
{
    Sink& sink = Instance();
    const std::scoped_lock guard(sink.lock);
    sink.to_stderr = on;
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
    std::FILE* opened = OpenFile(file, "w");
    if (opened == nullptr)
    {
        Warn("log", "cannot write the log file \"{}\"; logging to the terminal only",
             file.string());
        return false;
    }
    Sink& sink = Instance();
    const std::scoped_lock guard(sink.lock);
    if (sink.file != nullptr)
    {
        EmitRepeats(sink);
        std::fclose(sink.file);
    }
    sink.file = opened;
    sink.path = file;
    return true;
}

std::filesystem::path Log::Path()
{
    Sink& sink = Instance();
    const std::scoped_lock guard(sink.lock);
    return sink.file != nullptr ? sink.path : std::filesystem::path{};
}

void Log::Flush()
{
    Sink& sink = Instance();
    const std::scoped_lock guard(sink.lock);
    EmitRepeats(sink);
}

void Log::Close()
{
    Sink& sink = Instance();
    const std::scoped_lock guard(sink.lock);
    EmitRepeats(sink);
    if (sink.file != nullptr)
    {
        std::fclose(sink.file);
        sink.file = nullptr;
    }
}

std::size_t Log::CopyTailUnsafe(std::span<char> out) noexcept
{
    const std::size_t total = s_tail_written.load(std::memory_order_acquire);
    const std::size_t available = std::min(total, kTailRingBytes);
    const std::size_t count = std::min(available, out.size());
    if (count == 0U)
    {
        return 0U;
    }
    const std::size_t start = (total - count) % kTailRingBytes;
    const std::size_t first = std::min(count, kTailRingBytes - start);
    std::memcpy(out.data(), s_tail_ring.data() + start, first);
    if (count > first)
    {
        std::memcpy(out.data() + first, s_tail_ring.data(), count - first);
    }
    return count;
}

void Log::Write(Level level, std::string_view category, std::string_view message)
{
    Sink& sink = Instance();
    if (level > sink.level)
    {
        return;
    }
    const std::scoped_lock guard(sink.lock);
    if (sink.last_level == level && sink.last_category == category && sink.last_message == message)
    {
        ++sink.repeats;
        return;
    }
    EmitRepeats(sink);
    sink.last_level = level;
    sink.last_category = category;
    sink.last_message = message;
    Emit(sink, level, category, message);
}

}
