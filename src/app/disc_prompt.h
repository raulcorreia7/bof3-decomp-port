#pragma once

#include <filesystem>
#include <optional>
#include <string_view>

namespace bof3 {
std::filesystem::path ExecutableDir();

std::filesystem::path SettingsDir();

std::optional<std::filesystem::path> BrowseDiscFolder(const std::filesystem::path& default_dir);

void ShowDiscError(std::string_view message);

}
