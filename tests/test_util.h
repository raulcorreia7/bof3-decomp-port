#pragma once

#include <chrono>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace test_util
{

[[nodiscard]] inline std::filesystem::path MakeTempDir(std::string_view prefix)
{
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const std::filesystem::path dir = std::filesystem::temp_directory_path() /
                                      (std::string(prefix) + "-" + std::to_string(stamp));
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir, ec);
    return dir;
}

template <typename T, typename... Args>
[[nodiscard]] inline std::unique_ptr<T> MakeOnHeap(Args&&... args)
{
    return std::make_unique<T>(std::forward<Args>(args)...);
}

}
