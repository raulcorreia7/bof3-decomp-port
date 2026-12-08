#pragma once

#include "engine/game.h"

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace engine
{

inline constexpr unsigned kMaxInternalResSetting = 8U;
inline constexpr unsigned kUncappedFastForwardSpeed = 0U;
inline constexpr unsigned kDefaultFastForwardSpeed = 4U;
inline constexpr unsigned kMinFastForwardSpeed = 2U;
inline constexpr unsigned kMaxFastForwardSpeed = 8U;
inline constexpr unsigned kDefaultRewindBufferMb = 64U;
inline constexpr unsigned kMinRewindBufferMb = 32U;
inline constexpr unsigned kMaxRewindBufferMb = 128U;

struct Options
{
    std::filesystem::path disc;
    std::filesystem::path config;
    std::filesystem::path log_file;
    std::string log_level;
    int verbosity = 0;
    bool help = false;
    bool help_all = false;
    bool load_only = false;
    bool list_missing = false;
    long dump_after = 0;
    std::string dump_path;
    unsigned internal_res = 0;
    bool internal_res_given = false;
    std::uint32_t soak_seed = 0;
    std::filesystem::path input_script;

    bool headless = false;
    long frames = 0;
    std::string until_image;
    std::vector<long> shots;
    bool vram_dump = false;
    std::filesystem::path out_dir;
    std::filesystem::path report;
    std::filesystem::path audio_out;
    std::filesystem::path spu_log;
    std::filesystem::path digest_log;
    std::string diff_function;
    unsigned diff_nth = 1;
};

std::string HelpText(bool all, const Game& game);

Options ParseOptions(int argc, char** argv);

struct Settings
{
    std::filesystem::path disc;
    unsigned internal_res = 0;
    unsigned window_width = 0;
    unsigned window_height = 0;
    std::string log_level = {};

    // Video
    bool fullscreen = false;
    int aspect_mode = 0; // 0 = 4:3 Display, 1 = Native, 2 = Fill
    bool linear_filter = false;
    int dither_mode = 0; // 0 = Auto, 1 = Off, 2 = On
    int vsync_mode = 0; // 0 = Auto, 1 = Off, 2 = On
    int metrics_hud_mode = 0; // 0 = Off, 1 = Compact, 2 = Frametime Graph, 3 = Full Systems
    bool show_fps = false;
    bool debug_vram = false;

    // Audio
    float volume = 1.0F;
    bool muted = false;
    bool mute_on_focus_loss = true;
    bool pause_on_focus_loss = false;

    // Gameplay
    unsigned fast_forward_speed = kDefaultFastForwardSpeed;
    bool fast_forward_toggle = false;
    bool mute_fast_forward = true;
    bool rewind_enabled = true;
    unsigned rewind_buffer_mb = kDefaultRewindBufferMb;
    bool fast_cd_load = true;
};

Settings ReadSettings(const std::filesystem::path& file);

bool SaveDiscSetting(const std::filesystem::path& file, const std::filesystem::path& disc);

bool SaveWindowSize(const std::filesystem::path& file, unsigned width, unsigned height);

bool SaveSettings(const std::filesystem::path& file, const Settings& settings);

unsigned EffectiveInternalRes(const Options& options, const Settings& settings);

std::vector<std::filesystem::path> DiscCandidates(const Options& options, const Settings& settings,
                                                  const std::filesystem::path& exe_dir,
                                                  const std::filesystem::path& current_dir);

}
