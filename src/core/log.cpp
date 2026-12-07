#include "core/log.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <format>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>

#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

namespace bof3::Log {
namespace {
constexpr std::array<std::string_view, 4> kNames = {"error", "warn", "info", "debug"};
constexpr std::array<std::string_view, 4> kColors = {"\x1b[31m", "\x1b[33m", "", "\x1b[90m"};
constexpr std::string_view kReset = "\x1b[0m";
constexpr int kMillisecondsPerSecond = 1000;

struct Sink {
    std::mutex lock;
    std::atomic<Level> level = Level::Info;
    std::FILE* file = nullptr;
    std::filesystem::path path;
    bool to_stderr = true;
    Level last_level = Level::Info;
    std::string last_category;
    std::string last_message;
    long repeats = 0;
};

Sink& Instance() {
    static Sink sink;
    return sink;
}

bool ColorWanted() {
#ifdef _WIN32
    return false;
#else
    const char* no_color = std::getenv("NO_COLOR");
    return (no_color == nullptr || *no_color == '\0') && isatty(STDERR_FILENO) != 0;
#endif
}

bool LocalTime(std::time_t seconds, std::tm& out) {
#ifdef _WIN32
    return localtime_s(&out, &seconds) == 0;
#else
    return localtime_r(&seconds, &out) != nullptr;
#endif
}

std::string Stamp() {
    const auto now = std::chrono::system_clock::now();
    const auto since_epoch =
        std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch());
    const std::time_t seconds = std::chrono::system_clock::to_time_t(now);
    std::tm local{};
    if (!LocalTime(seconds, local)) {
        return "00:00:00.000";
    }
    return std::format("{:02}:{:02}:{:02}.{:03}", local.tm_hour, local.tm_min, local.tm_sec,
                       static_cast<int>(since_epoch.count() % kMillisecondsPerSecond));
}

std::string Line(Level level, std::string_view category, std::string_view message) {
    std::string name(kNames[static_cast<std::size_t>(level)]);
    for (char& c : name) {
        c = static_cast<char>(c - ('a' - 'A'));
    }
    return std::format("{}  {:<5} {:<7} {}", Stamp(), name, category, message);
}

void Emit(Sink& sink, Level level, std::string_view category, std::string_view message) {
    const std::string line = Line(level, category, message);
    if (sink.file != nullptr) {
        std::fprintf(sink.file, "%s\n", line.c_str());
        std::fflush(sink.file);
    }
    if (sink.to_stderr) {
        static const bool color = ColorWanted();
        const std::string_view tint = color ? kColors[static_cast<std::size_t>(level)] : "";
        const std::string_view reset = color && !tint.empty() ? kReset : "";
        std::fprintf(stderr, "%.*s%s%.*s\n", static_cast<int>(tint.size()), tint.data(),
                     line.c_str(), static_cast<int>(reset.size()), reset.data());
    }
}

void EmitRepeats(Sink& sink) {
    if (sink.repeats > 0) {
        Emit(sink, sink.last_level, sink.last_category,
             std::format("last message repeated {} times", sink.repeats));
        sink.repeats = 0;
    }
}

}

std::optional<Level> ParseLevel(std::string_view name) {
    for (std::size_t i = 0; i < kNames.size(); ++i) {
        if (name == kNames[i]) {
            return static_cast<Level>(i);
        }
    }
    return std::nullopt;
}

Level Shift(Level level, int steps) {
    const int last = static_cast<int>(kNames.size()) - 1;
    const int shifted = static_cast<int>(level) + steps;
    return static_cast<Level>(std::clamp(shifted, 0, last));
}

void SetLevel(Level level) {
    Instance().level = level;
}

Level GetLevel() {
    return Instance().level;
}

void SetStderr(bool on) {
    Sink& sink = Instance();
    const std::scoped_lock guard(sink.lock);
    sink.to_stderr = on;
}

bool Open(const std::filesystem::path& file) {
    Close();
    std::error_code ec;
    if (file.has_parent_path()) {
        std::filesystem::create_directories(file.parent_path(), ec);
    }
    std::filesystem::path previous = file;
    previous.replace_extension(".previous" + file.extension().string());
    if (std::filesystem::exists(file, ec)) {
        std::filesystem::rename(file, previous, ec);
    }
    std::FILE* opened = std::fopen(file.string().c_str(), "w");
    if (opened == nullptr) {
        Warn("log", "cannot write the log file \"{}\"; logging to the terminal only",
             file.string());
        return false;
    }
    Sink& sink = Instance();
    const std::scoped_lock guard(sink.lock);
    if (sink.file != nullptr) {
        EmitRepeats(sink);
        std::fclose(sink.file);
    }
    sink.file = opened;
    sink.path = file;
    return true;
}

std::filesystem::path Path() {
    Sink& sink = Instance();
    const std::scoped_lock guard(sink.lock);
    return sink.file != nullptr ? sink.path : std::filesystem::path{};
}

void Flush() {
    Sink& sink = Instance();
    const std::scoped_lock guard(sink.lock);
    EmitRepeats(sink);
}

void Close() {
    Sink& sink = Instance();
    const std::scoped_lock guard(sink.lock);
    EmitRepeats(sink);
    if (sink.file != nullptr) {
        std::fclose(sink.file);
        sink.file = nullptr;
    }
}

void Write(Level level, std::string_view category, std::string_view message) {
    Sink& sink = Instance();
    if (level > sink.level) {
        return;
    }
    const std::scoped_lock guard(sink.lock);
    if (sink.last_level == level && sink.last_category == category &&
        sink.last_message == message) {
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
