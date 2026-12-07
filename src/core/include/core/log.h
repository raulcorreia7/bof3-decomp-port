#pragma once

#include <filesystem>
#include <format>
#include <optional>
#include <string_view>
#include <utility>

namespace bof3::Log {
enum class Level { Error, Warn, Info, Debug };

std::optional<Level> ParseLevel(std::string_view name);

Level Shift(Level level, int steps);

void SetLevel(Level level);

Level GetLevel();

void SetStderr(bool on);

bool Open(const std::filesystem::path& file);

std::filesystem::path Path();

void Flush();

void Close();

void Write(Level level, std::string_view category, std::string_view message);

template <typename... Args>
void Print(Level level, std::string_view category, std::format_string<Args...> format,
           Args&&... args) {
    if (level <= GetLevel()) {
        Write(level, category, std::format(format, std::forward<Args>(args)...));
    }
}

template <typename... Args>
void Error(std::string_view category, std::format_string<Args...> format, Args&&... args) {
    Print(Level::Error, category, format, std::forward<Args>(args)...);
}

template <typename... Args>
void Warn(std::string_view category, std::format_string<Args...> format, Args&&... args) {
    Print(Level::Warn, category, format, std::forward<Args>(args)...);
}

template <typename... Args>
void Info(std::string_view category, std::format_string<Args...> format, Args&&... args) {
    Print(Level::Info, category, format, std::forward<Args>(args)...);
}

template <typename... Args>
void Debug(std::string_view category, std::format_string<Args...> format, Args&&... args) {
    Print(Level::Debug, category, format, std::forward<Args>(args)...);
}

}
