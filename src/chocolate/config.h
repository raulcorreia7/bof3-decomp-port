#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace chocolate
{

struct VBlankAnchor
{
    std::string event;
    std::int64_t offset = 0;
};

struct Config
{
    std::filesystem::path disc;
    bool fullscreen = false;
    bool integer_scale = false;
    float volume = 1.0F;
    bool muted = false;
    std::filesystem::path save_dir;
};

struct Options
{
    std::filesystem::path disc;
    std::filesystem::path config;
    bool fullscreen = false;
    bool fullscreen_given = false;
    bool integer_scale = false;
    bool integer_scale_given = false;
    bool headless = false;
    bool mute_audio = false;
    bool help = false;
    std::int64_t frames = 0;
    std::filesystem::path input_script;
    std::filesystem::path out_dir;
    std::filesystem::path digest_log;
    std::vector<VBlankAnchor> shots;
    std::vector<VBlankAnchor> dump_at;
    std::string dump_path;
};

[[nodiscard]] bool ParseVBlankAnchor(std::string_view text, VBlankAnchor& out);
[[nodiscard]] std::vector<VBlankAnchor> ParseAnchorList(std::string_view list);
[[nodiscard]] Options ParseOptions(int argc, char** argv);
[[nodiscard]] std::string HelpText(std::string_view exe_name);
void ParsePlainConfig(std::string_view text, Config& out);
[[nodiscard]] std::optional<std::filesystem::path> ReadDiscPathFromToml(std::string_view text);
[[nodiscard]] std::vector<std::filesystem::path>
DiscCandidates(const Options& opt, const Config& cfg, const std::filesystem::path& exe_dir,
               const std::filesystem::path& config_dir, const std::filesystem::path& cwd);

} // namespace chocolate
