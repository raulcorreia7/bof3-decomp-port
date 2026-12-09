#pragma once

#include "core/clock.h"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace chocolate
{

struct Config
{
    std::filesystem::path disc;
    bool fullscreen = false;
    bool integer_scale = false;
};

struct Options
{
    std::filesystem::path disc;
    std::filesystem::path config;
    std::optional<bool> fullscreen;
    std::optional<bool> integer_scale;
    bool headless = false;
    bool mute_audio = false;
    bool help = false;
    std::int64_t frames = 0;
    std::filesystem::path out_dir;
    std::filesystem::path digest_log;
    std::vector<core::VBlankAnchor> shots;
    std::vector<core::VBlankAnchor> dump_at;
    std::string dump_path;
};

[[nodiscard]] Options ParseOptions(int argc, char** argv);
[[nodiscard]] std::string HelpText(std::string_view exe_name);
void ParsePlainConfig(std::string_view text, Config& out);
[[nodiscard]] Config LoadConfig(const Options& opt, const std::filesystem::path& exe_dir,
                                const std::filesystem::path& cfg_dir);

} // namespace chocolate
