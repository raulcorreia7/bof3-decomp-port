// First-run folder picker for locating the user's Breath of Fire III disc files via SDL3.
#pragma once

#include <filesystem>
#include <optional>
#include <string_view>

namespace bof3 {

// The folder holding the bof3 executable, or empty if SDL cannot determine it.
std::filesystem::path ExecutableDir();

// The settings folder: beside bof3 when `bof3.toml` or `portable.txt` is there, else per-user.
std::filesystem::path SettingsDir();

// Opens a native folder picker starting at `default_dir`; nullopt if cancelled or unavailable.
std::optional<std::filesystem::path> BrowseDiscFolder(const std::filesystem::path& default_dir);

// Shows a native error message box when an interactive launch cannot open the disc.
void ShowDiscError(std::string_view message);

}  // namespace bof3
