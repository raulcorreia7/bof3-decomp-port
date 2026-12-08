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
inline constexpr int kDefaultHangTimeoutSec = 20;

struct Options
{
    std::filesystem::path disc;
    std::filesystem::path mods_dir;
    std::filesystem::path config;
    std::filesystem::path log_file;
    std::string log_level;
    int verbosity = 0;
    bool help = false;
    bool help_all = false;
    bool doctor = false;
    bool load_only = false;
    bool list_missing = false;
    std::string save_cmd;
    std::filesystem::path save_mcr;
    std::filesystem::path save_io;
    int save_slot = 0;
    std::string save_format;
    std::int64_t dump_after = 0;
    std::string dump_path;
    unsigned internal_res = 0;
    bool internal_res_given = false;
    std::uint32_t soak_seed = 0;
    std::filesystem::path input_script;

    bool headless = false;
    bool offscreen = false;
    bool mute_audio = false;
    bool unthrottled = false;
    bool fast_cd_load = false;
    int hud_mode = -1;
    std::int64_t frames = 0;
    std::string until_image;
    std::vector<std::int64_t> shots;
    bool vram_dump = false;
    std::filesystem::path out_dir;
    std::filesystem::path report;
    std::filesystem::path audio_out;
    std::filesystem::path spu_log;
    std::filesystem::path digest_log;
    std::filesystem::path crash_dir;
    std::filesystem::path record_input;
    std::filesystem::path load_snapshot;
    std::filesystem::path save_snapshot;
    std::filesystem::path sim_setup;
    int hang_timeout = kDefaultHangTimeoutSec;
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
    int tex_3d_filter = 0; // 0 = Nearest, 1 = Bilinear, 2 = Sharp Bilinear
    int dither_mode = 0; // 0 = Auto, 1 = Off, 2 = On
    bool color_24bit = false;
    int post_shader = 0; // 0 = Off, 1 = Scanlines, 2 = CRT, 3 = LCD
    bool flash_reduction = false;
    int vsync_mode = 0; // 0 = Auto, 1 = Off, 2 = On
    int metrics_hud_mode = 0; // 0 = Off, 1 = Horizontal, 2 = Compact, 3 = Graph, 4 = Full Systems
    bool show_fps = false;
    bool debug_vram = false;

    // Audio
    float volume = 1.0F;
    float music_volume = 1.0F;
    float sfx_volume = 1.0F;
    int audio_latency_mode = 1; // 0 = Low (25ms), 1 = Balanced (35ms), 2 = Safe (50ms)
    bool muted = false;
    bool mute_output = false;
    bool mute_on_focus_loss = true;
    bool pause_on_focus_loss = false;

    // Gameplay & QoL
    unsigned fast_forward_speed = kDefaultFastForwardSpeed;
    bool fast_forward_toggle = false;
    bool mute_fast_forward = true;
    bool rewind_enabled = true;
    unsigned rewind_buffer_mb = kDefaultRewindBufferMb;
    int glyph_style = 0; // 0 = Auto, 1 = PlayStation, 2 = Xbox, 3 = Switch
    bool turbo_confirm = false;
    bool input_display = false;
    bool suspend_on_quit = false;
    bool fast_cd_load = false;
};

Settings ReadSettings(const std::filesystem::path& file);

bool SaveDiscSetting(const std::filesystem::path& file, const std::filesystem::path& disc);

bool SaveWindowSize(const std::filesystem::path& file, unsigned width, unsigned height);

bool SaveSettings(const std::filesystem::path& file, const Settings& settings);

unsigned EffectiveInternalRes(const Options& options, const Settings& settings);

[[nodiscard]] bool EffectiveFastCdLoad(const Options& options, const Settings& settings) noexcept;

std::vector<std::filesystem::path> DiscCandidates(const Options& options, const Settings& settings,
                                                  const std::filesystem::path& exe_dir,
                                                  const std::filesystem::path& current_dir);

}
