#pragma once

#include <cstddef>
#include <filesystem>
#include <format>
#include <optional>
#include <span>
#include <string_view>
#include <utility>

namespace core
{

enum class LogLevel
{
    Error,
    Warn,
    Info,
    Debug
};

struct Log
{
    using Level = LogLevel;

    static std::optional<Level> ParseLevel(std::string_view name);
    static Level Shift(Level level, int steps);
    static void SetLevel(Level level);
    static Level GetLevel();
    static void SetStderr(bool on);
    static bool Open(const std::filesystem::path& file);
    static std::filesystem::path Path();
    static void Flush();
    static void Close();
    static std::size_t CopyTailUnsafe(std::span<char> out) noexcept;
    static void Write(Level level, std::string_view category, std::string_view message);

    template <typename... Args>
    static void Print(Level level, std::string_view category, std::format_string<Args...> format,
                      Args&&... args)
    {
        if (level <= GetLevel())
        {
            Write(level, category, std::format(format, std::forward<Args>(args)...));
        }
    }

    template <typename... Args>
    static void Error(std::string_view category, std::format_string<Args...> format, Args&&... args)
    {
        Print(Level::Error, category, format, std::forward<Args>(args)...);
    }

    template <typename... Args>
    static void Warn(std::string_view category, std::format_string<Args...> format, Args&&... args)
    {
        Print(Level::Warn, category, format, std::forward<Args>(args)...);
    }

    template <typename... Args>
    static void Info(std::string_view category, std::format_string<Args...> format, Args&&... args)
    {
        Print(Level::Info, category, format, std::forward<Args>(args)...);
    }

    template <typename... Args>
    static void Debug(std::string_view category, std::format_string<Args...> format, Args&&... args)
    {
        Print(Level::Debug, category, format, std::forward<Args>(args)...);
    }
};

}
