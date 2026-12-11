#pragma once

#include "engine/cheats.h"
#include "engine/keybindings.h"
#include "machine/game.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace engine
{

inline constexpr unsigned kMaxInternalResSetting = 8U;
inline constexpr int kDefaultHudOpacity = 60;
inline constexpr unsigned kUncappedFastForwardSpeed = 0U;
inline constexpr unsigned kDefaultFastForwardSpeed = 4U;
inline constexpr unsigned kMinFastForwardSpeed = 2U;
inline constexpr unsigned kMaxFastForwardSpeed = 32U;
inline constexpr int kInstantMessageSpeed = 0;
inline constexpr int kDefaultHangTimeoutSec = 20;

struct Options
{
    std::filesystem::path disc;
    std::filesystem::path config;
    std::filesystem::path log_file;
    std::string log_level;
    std::string log_channels;
    int verbosity = 0;
    bool help = false;
    bool help_all = false;
    bool version = false;
    bool doctor = false;
    bool load_only = false;
    bool list_missing = false;
    std::string save_cmd;
    std::filesystem::path save_mcr;
    std::filesystem::path save_io;
    int save_slot = 0;
    std::string save_format;
    std::vector<VBlankAnchor> dump_at;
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
    bool vanilla = false;
    bool dev_mode = false;
    unsigned turbo = 0;
    int hud_mode = -1;
    std::string ui_open;
    std::int64_t frames = 0;
    std::string until_image;
    std::vector<VBlankAnchor> shots;
    bool vram_dump = false;
    std::filesystem::path out_dir;
    std::filesystem::path report;
    std::filesystem::path audio_out;
    std::filesystem::path spu_log;
    std::filesystem::path digest_log;
    std::filesystem::path crash_dir;
    std::filesystem::path decode_crash;
    std::filesystem::path record_input;
    std::filesystem::path load_snapshot;
    std::filesystem::path save_snapshot;
    std::filesystem::path sim_setup;
    int hang_timeout = kDefaultHangTimeoutSec;
    std::optional<bool> fullscreen_override;
    std::vector<std::string> set_overrides;
    std::string parse_error;
};

[[nodiscard]] std::optional<bool> ParseBoolText(std::string_view text);

std::string HelpText(bool all, const machine::Game& game);

Options ParseOptions(int argc, char** argv);

inline constexpr int kDefaultAspectMode = 4;

struct Settings
{
    std::filesystem::path disc;
    unsigned internal_res = 1U;
    unsigned window_width = 0;
    unsigned window_height = 0;
    std::string log_level = {};
    std::string log_channels = {};

    bool fullscreen = false;
    int aspect_mode = kDefaultAspectMode;
    int widescreen_mode = 0;
    bool linear_filter = false;
    int present_shader = 1;
    int tex_3d_filter = 0;
    int texture_scale = 0;
    int texture_scale_algo = 0;
    int texture_policy = 0;
    int aa_mode = 0;
    int dither_mode = 0;
    bool color_24bit = false;
    bool chroma_smooth = false;
    int post_aa_mode = 0;
    int display_effect = 0;
    bool flash_reduction = false;
    int vsync_mode = 1;
    int metrics_hud_mode = 0;
    bool show_fps = false;
    bool debug_vram = false;
    int hud_opacity = kDefaultHudOpacity;
    int hud_corner = 0;

    float volume = 1.0F;
    float music_volume = 1.0F;
    float sfx_volume = 1.0F;
    int audio_latency_mode = 1;
    bool audio_low_pass = false;
    bool muted = false;
    bool mute_output = false;
    bool mute_on_focus_loss = false;
    bool pause_on_focus_loss = false;
    std::string audio_device = {};

    unsigned fast_forward_speed = kDefaultFastForwardSpeed;
    bool fast_forward_toggle = false;
    bool battle_fast_forward = false;
    bool mute_fast_forward = false;
    bool rewind_enabled = false;
    int glyph_style = 0;
    bool turbo_confirm = false;
    bool input_display = false;
    bool suspend_on_quit = false;
    bool auto_save_area = false;
    bool skip_logo = false;
    int crash_backup_minutes = 0;
    bool fast_cd_load = false;
    int message_speed = 1;
    bool intro_fade = false;
    bool developer_mode = false;
    std::string memcard_slot1 = "card1.mcr";
    std::string memcard_slot2 = "card2.mcr";
    std::array<std::string, 6> radial_slots = {
        "save", "load", "rewind", "fast_forward", "fast_story", "menu",
    };
    CheatSettings cheats{};
};

Settings ReadSettings(const std::filesystem::path& file);

bool SaveDiscSetting(const std::filesystem::path& file, const std::filesystem::path& disc);

bool SaveWindowSize(const std::filesystem::path& file, unsigned width, unsigned height);

struct LaunchOverrides
{
    Settings file;
    Settings launch;
};

bool SaveSettings(const std::filesystem::path& file, const Settings& settings,
                  const LaunchOverrides* overrides = nullptr);

bool UpdateConfigSection(const std::filesystem::path& file, std::string_view section,
                         std::string_view section_toml);

bool ApplySettingAssignment(Settings& settings, std::string_view assignment,
                            std::string* error_out = nullptr);

bool ApplyCliSettingOverrides(const Options& options, Settings& settings,
                              std::string* error_out = nullptr);

[[nodiscard]] std::filesystem::path ResolveConfigPath(const Options& options,
                                                      const std::filesystem::path& settings_dir,
                                                      std::string_view config_name);

unsigned EffectiveInternalRes(const Options& options, const Settings& settings);

[[nodiscard]] bool EffectiveFastCdLoad(const Options& options, const Settings& settings) noexcept;

std::vector<std::filesystem::path> DiscCandidates(const Options& options, const Settings& settings,
                                                  const std::filesystem::path& exe_dir,
                                                  const std::filesystem::path& current_dir);

}
