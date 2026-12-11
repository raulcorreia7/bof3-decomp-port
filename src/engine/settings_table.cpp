#include "engine/settings_table.h"

#if BOF3_FEATURE_CHEATS
#include "engine/cheats.h"
#endif
#include "core/math.h"
#include "engine/options.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace engine
{
namespace
{

template <bool Settings::* Field> bool GetBoolField(const Settings& s)
{
    return s.*Field;
}

template <bool Settings::* Field> void SetBoolField(Settings& s, bool v)
{
    s.*Field = v;
}

template <int Settings::* Field> int GetIntField(const Settings& s)
{
    return s.*Field;
}

template <int Settings::* Field> void SetIntField(Settings& s, int v)
{
    s.*Field = v;
}

template <unsigned Settings::* Field> int GetUIntField(const Settings& s)
{
    return static_cast<int>(s.*Field);
}

template <unsigned Settings::* Field> void SetUIntField(Settings& s, int v)
{
    s.*Field = v > 0 ? static_cast<unsigned>(v) : 0U;
}

template <float Settings::* Field> float GetFloatField(const Settings& s)
{
    return s.*Field;
}

template <float Settings::* Field> void SetFloatField(Settings& s, float v)
{
    s.*Field = v;
}

template <std::string Settings::* Field> std::string GetStrField(const Settings& s)
{
    return s.*Field;
}

template <std::string Settings::* Field> void SetStrField(Settings& s, std::string_view v)
{
    s.*Field = std::string(v);
}

template <std::size_t Slot> std::string GetRadialSlot(const Settings& s)
{
    return s.radial_slots[Slot];
}

template <std::size_t Slot> void SetRadialSlot(Settings& s, std::string_view v)
{
    s.radial_slots[Slot] = std::string(v);
}

template <std::filesystem::path Settings::* Field> std::string GetPathField(const Settings& s)
{
    return (s.*Field).generic_string();
}

template <std::filesystem::path Settings::* Field>
void SetPathField(Settings& s, std::string_view v)
{
    s.*Field = std::filesystem::path(v);
}

#if BOF3_FEATURE_CHEATS
template <bool CheatSettings::* Field> bool GetCheatBool(const Settings& s)
{
    return s.cheats.*Field;
}

template <bool CheatSettings::* Field> void SetCheatBool(Settings& s, bool v)
{
    s.cheats.*Field = v;
}

template <int CheatSettings::* Field> int GetCheatInt(const Settings& s)
{
    return s.cheats.*Field;
}

template <int CheatSettings::* Field> void SetCheatInt(Settings& s, int v)
{
    s.cheats.*Field = ClampCheatMultiplier(v);
}
#endif

#if BOF3_FEATURE_VIDEO_FILTERS
int GetLinearFilterInt(const Settings& s)
{
    return s.linear_filter ? 1 : 0;
}

void SetLinearFilterInt(Settings& s, int v)
{
    s.linear_filter = (v != 0);
}
#endif

#if BOF3_FEATURE_FAST_FORWARD
int GetFastForwardModeInt(const Settings& s)
{
    return s.fast_forward_toggle ? 1 : 0;
}

void SetFastForwardModeInt(Settings& s, int v)
{
    s.fast_forward_toggle = (v != 0);
}
#endif

#if BOF3_FEATURE_VIDEO_FILTERS
int NormalizeInternalRes(std::int64_t raw)
{
    return static_cast<int>(
        core::Clamp<std::int64_t>(raw, 0, static_cast<std::int64_t>(kMaxInternalResSetting)));
}
#endif

int NormalizePositive(std::int64_t raw)
{
    return raw > 0 ? static_cast<int>(raw) : 0;
}

#if BOF3_FEATURE_HUD
int NormalizeHudMode(std::int64_t raw)
{
    constexpr std::int64_t kMaxMetricsHudMode = 2;
    return static_cast<int>(core::Clamp<std::int64_t>(raw, 0, kMaxMetricsHudMode));
}

int NormalizeHudOpacity(std::int64_t raw)
{
    constexpr std::int64_t kMaxHudOpacity = 100;
    return static_cast<int>(core::Clamp<std::int64_t>(raw, 0, kMaxHudOpacity));
}
#endif

#if BOF3_FEATURE_FAST_FORWARD
int NormalizeFastForwardSpeedValue(std::int64_t value)
{
    constexpr unsigned kSpeed2x = 2U;
    constexpr unsigned kSpeed3x = 3U;
    constexpr unsigned kSpeed4x = 4U;
    constexpr unsigned kSpeed8x = 8U;
    constexpr unsigned kSpeed16x = 16U;
    constexpr std::int64_t kSpeed4xMax = 6;
    constexpr std::int64_t kSpeed8xMax = 12;
    constexpr std::int64_t kSpeed16xMax = 24;
    if (value <= 0)
    {
        return static_cast<int>(kUncappedFastForwardSpeed);
    }
    if (std::cmp_less_equal(value, kSpeed2x))
    {
        return static_cast<int>(kSpeed2x);
    }
    if (std::cmp_equal(value, kSpeed3x))
    {
        return static_cast<int>(kSpeed3x);
    }
    if (value <= kSpeed4xMax)
    {
        return static_cast<int>(kSpeed4x);
    }
    if (value <= kSpeed8xMax)
    {
        return static_cast<int>(kSpeed8x);
    }
    if (value <= kSpeed16xMax)
    {
        return static_cast<int>(kSpeed16x);
    }
    return static_cast<int>(kMaxFastForwardSpeed);
}
#endif

#if BOF3_FEATURE_CHEATS
int NormalizeCheatMult(std::int64_t raw)
{
    return ClampCheatMultiplier(static_cast<int>(raw));
}
#endif

#if BOF3_FEATURE_VIDEO_FILTERS
constexpr std::array<ChoiceOption, 9> kInternalResChoices = {{
    {"0", "Auto", 0},
    {"1", "1x", 1},
    {"2", "2x", 2},
    {"3", "3x", 3},
    {"4", "4x", 4},
    {"5", "5x", 5},
    {"6", "6x", 6},
    {"7", "7x", 7},
    {"8", "8x", 8},
}};
#endif

#if BOF3_FEATURE_WIDESCREEN
constexpr std::array<ChoiceOption, 5> kAspectChoices = {{
    {"console", "Console PAR", 4},
    {"display", "Native", 0},
    {"integer", "Integer", 1},
    {"fill", "Stretch", 2},
    {"crop_16_9", "16:9 Crop", 3},
}};

constexpr std::array<ChoiceOption, 6> kWidescreenChoices = {{
    {"off", "Off", 0},
    {"16_10", "16:10", 1},
    {"16_9", "16:9", 2},
    {"21_9", "21:9", 3},
    {"auto", "Automatic", 4},
    {"18_9", "18:9", 5},
}};
#endif

struct LookPresetSpec
{
    unsigned internal_res = 1U;
    int aspect_mode = kDefaultAspectMode;
    int aa_mode = 0;
    int texture_scale = 0;
    int texture_scale_algo = 0;
    int tex_3d_filter = 0;
    int present_shader = 1;
    int post_aa_mode = 0;
    int display_effect = 0;
    int dither_mode = 0;
    bool color_24bit = false;
    bool chroma_smooth = false;
    bool linear_filter = false;
};

constexpr std::array<LookPresetSpec, 5> kLookPresets = {{
    {1U, 4, 0, 0, 0, 0, 1, 0, 0, 0, false, false, false},
    {4U, 0, 1, 0, 0, 3, 4, 0, 0, 1, true, true, false},
    {4U, 0, 0, 2, 2, 2, 5, 2, 0, 3, true, true, true},
    {2U, 0, 0, 0, 0, 0, 0, 0, 2, 0, false, true, true},
    {4U, 0, 2, 2, 1, 3, 7, 2, 0, 3, true, true, true},
}};

#if BOF3_FEATURE_VIDEO_FILTERS
constexpr std::array<ChoiceOption, 2> kFilterChoices = {{
    {"nearest", "Nearest", 0},
    {"bilinear", "Bilinear", 1},
}};

constexpr std::array<ChoiceOption, 6> kLookPresetChoices = {{
    {"faithful", "Faithful", 0},
    {"crisp", "Crisp", 1},
    {"smooth", "Smooth", 2},
    {"crt", "CRT", 3},
    {"modern_hd", "Modern HD", 4},
    {"custom", "Custom", 5},
}};

int GetLookPresetField(const Settings& s)
{
    return DetectLookPreset(s);
}

void SetLookPresetField(Settings& s, int v)
{
    ApplyLookPreset(s, v);
}

constexpr std::array<ChoiceOption, 8> kOutputFilterChoices = {{
    {"sharp_bilinear", "Sharp Bilinear", 0},
    {"nearest", "Nearest", 1},
    {"bilinear", "Bilinear", 2},
    {"bicubic", "Bicubic", 3},
    {"pixel_art_aa", "Pixel-Art AA", 4},
    {"lanczos", "Lanczos", 5},
    {"cas", "CAS", 6},
    {"fsr1", "FSR1 (EASU+RCAS)", 7},
}};

constexpr std::array<ChoiceOption, 4> kTexFilterChoices = {{
    {"nearest", "Nearest", 0},
    {"bilinear", "Bilinear", 1},
    {"sharp_bilinear", "Sharp Bilinear", 2},
    {"pixel_art_aa", "Pixel-Art AA", 3},
}};
#endif

#if BOF3_FEATURE_TEXTURE_SCALE
constexpr std::array<ChoiceOption, 3> kTexScaleChoices = {{
    {"off", "Off", 0},
    {"2x", "2x", 2},
    {"4x", "4x", 4},
}};

constexpr std::array<ChoiceOption, 4> kTexScaleAlgoChoices = {{
    {"xbrz", "xBRZ", 0},
    {"mmpx", "MMPX", 1},
    {"scalefx", "ScaleFX", 2},
    {"hqx", "hqx", 3},
}};
#endif

#if BOF3_FEATURE_VIDEO_FILTERS
constexpr std::array<ChoiceOption, 4> kAaModeChoices = {{
    {"off", "Off", 0},
    {"msaa_2x", "MSAA 2x", 1},
    {"msaa_4x", "MSAA 4x", 2},
    {"ssaa_2x", "SSAA 2x", 3},
}};

constexpr std::array<ChoiceOption, 3> kPostAaChoices = {{
    {"off", "Off", 0},
    {"fxaa", "FXAA", 1},
    {"smaa", "SMAA", 2},
}};

constexpr std::array<ChoiceOption, 7> kDisplayEffectChoices = {{
    {"off", "Off", 0},
    {"crt", "CRT Light", 1},
    {"crt_heavy", "CRT Heavy", 2},
    {"ntsc", "NTSC Composite", 3},
    {"lcd", "LCD Grid", 4},
    {"ntsc_crt", "NTSC + CRT Light", 5},
    {"ntsc_crt_heavy", "NTSC + CRT Heavy", 6},
}};

constexpr std::array<ChoiceOption, 3> kTexturePolicyChoices = {{
    {"all", "All Textures", 0},
    {"polys_only", "Polygons Only", 1},
    {"sprites_only", "Sprites Only", 2},
}};

constexpr std::array<ChoiceOption, 4> kDitherChoices = {{
    {"auto", "Auto", 0},
    {"off", "Off", 1},
    {"on", "On", 2},
    {"deband", "Deband", 3},
}};
#endif

constexpr std::array<ChoiceOption, 3> kVsyncChoices = {{
    {"auto", "Auto", 0},
    {"off", "Off", 1},
    {"on", "On", 2},
}};

#if BOF3_FEATURE_HUD
constexpr std::array<ChoiceOption, 3> kMetricsHudChoices = {{
    {"0", "Off", 0},
    {"1", "Simple", 1},
    {"2", "Detailed", 2},
}};

constexpr std::array<ChoiceOption, 4> kHudCornerChoices = {{
    {"top_left", "Top Left", 0},
    {"top_right", "Top Right", 1},
    {"bottom_left", "Bottom Left", 2},
    {"bottom_right", "Bottom Right", 3},
}};
#endif

constexpr std::array<ChoiceOption, 3> kAudioLatencyChoices = {{
    {"low", "Low (25 ms)", 0},
    {"balanced", "Balanced (35 ms)", 1},
    {"safe", "Safe (50 ms)", 2},
}};

#if BOF3_FEATURE_FAST_FORWARD
constexpr std::array<ChoiceOption, 7> kFastForwardSpeedChoices = {{
    {"2", "2x", 2},
    {"3", "3x", 3},
    {"4", "4x", 4},
    {"8", "8x", 8},
    {"16", "16x", 16},
    {"32", "32x", 32},
    {"0", "Max", 0},
}};

constexpr std::array<ChoiceOption, 4> kMessageSpeedChoices = {{
    {"1", "1x", 1},
    {"2", "2x", 2},
    {"4", "4x", 4},
    {"instant", "Instant", kInstantMessageSpeed},
}};

constexpr std::array<ChoiceOption, 2> kFastForwardModeChoices = {{
    {"hold", "Hold", 0},
    {"toggle", "Toggle", 1},
}};
#endif

constexpr std::array<ChoiceOption, 4> kGlyphStyleChoices = {{
    {"auto", "Auto", 0},
    {"playstation", "PlayStation", 1},
    {"xbox", "Xbox", 2},
    {"switch", "Switch", 3},
}};

constexpr auto kSettingsTable = std::to_array<SettingSpec>({
    {
        .id = "disc.path",
        .type = SettingType::Path,
        .section = "disc",
        .key = "path",
        .cli_flag = "--disc",
        .cli_usage = "--disc PATH",
        .cli_group = "Play",
        .menu_page = SettingPage::None,
        .apply_mode = ApplyMode::Restart,
        .save_in_bulk = false,
        .help = "The same, as a switch",
        .get_string = &GetPathField<&Settings::disc>,
        .set_string = &SetPathField<&Settings::disc>,
    },
    {
        .id = "window.width",
        .type = SettingType::IntRange,
        .section = "window",
        .key = "width",
        .menu_page = SettingPage::None,
        .apply_mode = ApplyMode::Restart,
        .save_in_bulk = false,
        .help = "Saved window width in pixels",
        .default_int = 0,
        .int_min = 0,
        .int_max = 16384,
        .get_int = &GetUIntField<&Settings::window_width>,
        .set_int = &SetUIntField<&Settings::window_width>,
        .normalize_int = &NormalizePositive,
    },
    {
        .id = "window.height",
        .type = SettingType::IntRange,
        .section = "window",
        .key = "height",
        .menu_page = SettingPage::None,
        .apply_mode = ApplyMode::Restart,
        .save_in_bulk = false,
        .help = "Saved window height in pixels",
        .default_int = 0,
        .int_min = 0,
        .int_max = 16384,
        .get_int = &GetUIntField<&Settings::window_height>,
        .set_int = &SetUIntField<&Settings::window_height>,
        .normalize_int = &NormalizePositive,
    },
    {
        .id = "log.level",
        .type = SettingType::String,
        .section = "log",
        .key = "level",
        .cli_flag = "--log-level",
        .cli_usage = "--log-level LEVEL",
        .cli_group = "Settings",
        .menu_page = SettingPage::None,
        .apply_mode = ApplyMode::Restart,
        .save_in_bulk = false,
        .help = "Log error, warn, info or debug and above (default: info; [log] level in the file)",
        .default_string = "info",
        .get_string = &GetStrField<&Settings::log_level>,
        .set_string = &SetStrField<&Settings::log_level>,
    },
    {
        .id = "log.channels",
        .type = SettingType::String,
        .section = "log",
        .key = "channels",
        .cli_flag = "--log-channel",
        .cli_usage = "--log-channel SPEC",
        .cli_group = "Settings",
        .menu_page = SettingPage::None,
        .apply_mode = ApplyMode::Restart,
        .save_in_bulk = false,
        .help = "Per-channel log levels, e.g. cd=debug,spu=off ([log] channels in the file)",
        .get_string = &GetStrField<&Settings::log_channels>,
        .set_string = &SetStrField<&Settings::log_channels>,
    },
#if BOF3_FEATURE_VIDEO_FILTERS
    {
        .id = "video.look_preset",
        .type = SettingType::Choice,
        .section = "video",
        .key = "look_preset",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Basic,
        .label = "Look Preset",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .save_in_bulk = false,
        .help = "Curated visual preset (faithful, crisp, smooth, crt, modern_hd, or custom)",
        .default_int = 0,
        .choices = kLookPresetChoices,
        .get_int = &GetLookPresetField,
        .set_int = &SetLookPresetField,
    },
    {
        .id = "video.internal_res",
        .type = SettingType::Choice,
        .section = "video",
        .key = "internal_res",
        .cli_flag = "--internal-res",
        .cli_usage = "--internal-res N",
        .cli_group = "Settings",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Basic,
        .label = "Internal Resolution",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .config_as_int = true,
        .help = "Draw at N times the PS1 resolution (default: 1; 0 picks for the window)",
        .default_int = 1,
        .choices = kInternalResChoices,
        .get_int = &GetUIntField<&Settings::internal_res>,
        .set_int = &SetUIntField<&Settings::internal_res>,
        .normalize_int = &NormalizeInternalRes,
    },
#endif
#if BOF3_FEATURE_WIDESCREEN
    {
        .id = "video.aspect",
        .type = SettingType::Choice,
        .section = "video",
        .key = "aspect",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Basic,
        .label = "Aspect Ratio",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Viewport aspect ratio (console, display, integer, fill, or crop_16_9)",
        .default_int = 4,
        .choices = kAspectChoices,
        .get_int = &GetIntField<&Settings::aspect_mode>,
        .set_int = &SetIntField<&Settings::aspect_mode>,
    },
    {
        .id = "video.widescreen",
        .type = SettingType::Choice,
        .section = "video",
        .key = "widescreen",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Basic,
        .label = "Widescreen",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Render more geometry or automatically match the current display",
        .default_int = 0,
        .choices = kWidescreenChoices,
        .get_int = &GetIntField<&Settings::widescreen_mode>,
        .set_int = &SetIntField<&Settings::widescreen_mode>,
    },
#endif
    {
        .id = "video.fullscreen",
        .type = SettingType::Bool,
        .section = "video",
        .key = "fullscreen",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Basic,
        .label = "Fullscreen",
        .apply_mode = ApplyMode::Immediate,
        .help = "Borderless fullscreen window",
        .default_bool = false,
        .get_bool = &GetBoolField<&Settings::fullscreen>,
        .set_bool = &SetBoolField<&Settings::fullscreen>,
    },
#if BOF3_FEATURE_HUD
    {
        .id = "video.metrics_hud_mode",
        .type = SettingType::Choice,
        .section = "video",
        .key = "metrics_hud_mode",
        .cli_flag = "--hud-mode",
        .cli_usage = "--hud-mode N",
        .cli_group = "Developer",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Basic,
        .label = "Performance HUD",
        .apply_mode = ApplyMode::Immediate,
        .config_as_int = true,
        .help = "Override metrics HUD layout (0=Off, 1=Horizontal, 2=Compact, 3=Graph, 4=Full)",
        .default_int = 0,
        .choices = kMetricsHudChoices,
        .get_int = &GetIntField<&Settings::metrics_hud_mode>,
        .set_int = &SetIntField<&Settings::metrics_hud_mode>,
        .normalize_int = &NormalizeHudMode,
    },
#endif
#if BOF3_FEATURE_VIDEO_FILTERS
    {
        .id = "video.filter",
        .type = SettingType::Choice,
        .section = "video",
        .key = "filter",
        .menu_page = SettingPage::None,
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Output presentation filter (nearest or bilinear)",
        .default_int = 0,
        .choices = kFilterChoices,
        .get_int = &GetLinearFilterInt,
        .set_int = &SetLinearFilterInt,
    },
    {
        .id = "video.present_shader",
        .type = SettingType::Choice,
        .section = "video",
        .key = "present_shader",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "Output Filter",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Output scaling filter (sharp_bilinear, nearest, bilinear, bicubic, pixel_art_aa, "
                "lanczos, cas, or fsr1)",
        .default_int = 1,
        .choices = kOutputFilterChoices,
        .get_int = &GetIntField<&Settings::present_shader>,
        .set_int = &SetIntField<&Settings::present_shader>,
    },
    {
        .id = "video.tex_3d_filter",
        .type = SettingType::Choice,
        .section = "video",
        .key = "tex_3d_filter",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "Texture Filter",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Texture sampling filter for 3D, sprites, and 2D (nearest, bilinear, "
                "sharp_bilinear, or pixel_art_aa)",
        .default_int = 0,
        .choices = kTexFilterChoices,
        .get_int = &GetIntField<&Settings::tex_3d_filter>,
        .set_int = &SetIntField<&Settings::tex_3d_filter>,
    },
#endif
#if BOF3_FEATURE_TEXTURE_SCALE
    {
        .id = "video.texture_scale",
        .type = SettingType::Choice,
        .section = "video",
        .key = "texture_scale",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "Texture Scaling",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Upscale sprites and textures using the selected scaler (off, 2x, or 4x)",
        .default_int = 0,
        .choices = kTexScaleChoices,
        .get_int = &GetIntField<&Settings::texture_scale>,
        .set_int = &SetIntField<&Settings::texture_scale>,
    },
    {
        .id = "video.texture_scale_algo",
        .type = SettingType::Choice,
        .section = "video",
        .key = "texture_scale_algo",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "Texture Scaler",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Pixel-art texture scaling algorithm (xbrz, mmpx, scalefx, or hqx)",
        .default_int = 0,
        .choices = kTexScaleAlgoChoices,
        .get_int = &GetIntField<&Settings::texture_scale_algo>,
        .set_int = &SetIntField<&Settings::texture_scale_algo>,
    },
#endif
#if BOF3_FEATURE_VIDEO_FILTERS
    {
        .id = "video.aa_mode",
        .type = SettingType::Choice,
        .section = "video",
        .key = "aa_mode",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "Anti-Aliasing",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Internal render target anti-aliasing (off, msaa_2x, msaa_4x, or ssaa_2x)",
        .default_int = 0,
        .choices = kAaModeChoices,
        .get_int = &GetIntField<&Settings::aa_mode>,
        .set_int = &SetIntField<&Settings::aa_mode>,
    },
    {
        .id = "video.post_aa",
        .type = SettingType::Choice,
        .section = "video",
        .key = "post_aa",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "Post AA",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Anti-aliasing pass before scaling (off, fxaa, or smaa); combines freely with the "
                "display effect",
        .default_int = 0,
        .choices = kPostAaChoices,
        .get_int = &GetIntField<&Settings::post_aa_mode>,
        .set_int = &SetIntField<&Settings::post_aa_mode>,
    },
    {
        .id = "video.display_effect",
        .type = SettingType::Choice,
        .section = "video",
        .key = "display_effect",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "Display Effect",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Display-side effect after scaling (off, crt, crt_heavy, ntsc, lcd, "
                "ntsc_crt, or ntsc_crt_heavy)",
        .default_int = 0,
        .choices = kDisplayEffectChoices,
        .get_int = &GetIntField<&Settings::display_effect>,
        .set_int = &SetIntField<&Settings::display_effect>,
    },
    {
        .id = "video.texture_policy",
        .type = SettingType::Choice,
        .section = "video",
        .key = "texture_policy",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "Texture Policy",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help =
            "Which textures the 3D texture filter applies to (all, polys_only, or sprites_only)",
        .default_int = 0,
        .choices = kTexturePolicyChoices,
        .get_int = &GetIntField<&Settings::texture_policy>,
        .set_int = &SetIntField<&Settings::texture_policy>,
    },
    {
        .id = "video.dither",
        .type = SettingType::Choice,
        .section = "video",
        .key = "dither",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "Dithering",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "PS1 15-bit dithering mode (auto, off, on, or deband)",
        .default_int = 0,
        .choices = kDitherChoices,
        .get_int = &GetIntField<&Settings::dither_mode>,
        .set_int = &SetIntField<&Settings::dither_mode>,
    },
    {
        .id = "video.color_24bit",
        .type = SettingType::Bool,
        .section = "video",
        .key = "color_24bit",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "24-bit Color",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "24-bit color output instead of 15-bit PS1 RGB555",
        .default_bool = false,
        .get_bool = &GetBoolField<&Settings::color_24bit>,
        .set_bool = &SetBoolField<&Settings::color_24bit>,
    },
    {
        .id = "video.chroma_smooth",
        .type = SettingType::Bool,
        .section = "video",
        .key = "chroma_smooth",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "FMV Chroma Smoothing",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Smooth 24-bit MDEC movie chroma blocks while preserving luminance detail",
        .default_bool = false,
        .get_bool = &GetBoolField<&Settings::chroma_smooth>,
        .set_bool = &SetBoolField<&Settings::chroma_smooth>,
    },
#endif
    {
        .id = "video.flash_reduction",
        .type = SettingType::Bool,
        .section = "video",
        .key = "flash_reduction",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "Flash Reduction",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Soften full-screen white flashes",
        .default_bool = false,
        .get_bool = &GetBoolField<&Settings::flash_reduction>,
        .set_bool = &SetBoolField<&Settings::flash_reduction>,
    },
    {
        .id = "video.vsync",
        .type = SettingType::Choice,
        .section = "video",
        .key = "vsync",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "VSync",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Vertical sync mode",
        .default_int = 1,
        .choices = kVsyncChoices,
        .get_int = &GetIntField<&Settings::vsync_mode>,
        .set_int = &SetIntField<&Settings::vsync_mode>,
    },
#if BOF3_FEATURE_HUD
    {
        .id = "video.hud_opacity",
        .type = SettingType::IntRange,
        .section = "video",
        .key = "hud_opacity",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "HUD Opacity",
        .apply_mode = ApplyMode::Immediate,
        .help = "HUD background opacity percent",
        .default_int = kDefaultHudOpacity,
        .int_min = 0,
        .int_max = 100,
        .int_step = 5,
        .unit = "%",
        .get_int = &GetIntField<&Settings::hud_opacity>,
        .set_int = &SetIntField<&Settings::hud_opacity>,
        .normalize_int = &NormalizeHudOpacity,
    },
    {
        .id = "video.hud_corner",
        .type = SettingType::Choice,
        .section = "video",
        .key = "hud_corner",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "HUD Position",
        .apply_mode = ApplyMode::Immediate,
        .help = "Corner for the performance HUD",
        .default_int = 0,
        .choices = kHudCornerChoices,
        .get_int = &GetIntField<&Settings::hud_corner>,
        .set_int = &SetIntField<&Settings::hud_corner>,
    },
#endif
#if BOF3_FEATURE_INPUT_DISPLAY
    {
        .id = "gameplay.input_display",
        .type = SettingType::Bool,
        .section = "gameplay",
        .key = "input_display",
        .menu_page = SettingPage::Display,
        .menu_tier = SettingTier::Advanced,
        .label = "Input Display",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "On-screen controller input overlay",
        .default_bool = false,
        .get_bool = &GetBoolField<&Settings::input_display>,
        .set_bool = &SetBoolField<&Settings::input_display>,
    },
#endif
#if BOF3_FEATURE_HUD
    {
        .id = "video.show_fps",
        .type = SettingType::Bool,
        .section = "video",
        .key = "show_fps",
        .menu_page = SettingPage::None,
        .apply_mode = ApplyMode::Immediate,
        .help = "Legacy flag selecting the simple HUD when metrics_hud_mode is 0",
        .default_bool = false,
        .get_bool = &GetBoolField<&Settings::show_fps>,
        .set_bool = &SetBoolField<&Settings::show_fps>,
    },
#endif
    {
        .id = "video.debug_vram",
        .type = SettingType::Bool,
        .section = "video",
        .key = "debug_vram",
        .menu_page = SettingPage::Developer,
        .menu_tier = SettingTier::Basic,
        .label = "VRAM Viewer",
        .apply_mode = ApplyMode::Immediate,
        .help = "Show the full 1024x512 PS1 VRAM",
        .default_bool = false,
        .get_bool = &GetBoolField<&Settings::debug_vram>,
        .set_bool = &SetBoolField<&Settings::debug_vram>,
    },
    {
        .id = "audio.volume",
        .type = SettingType::FloatRange,
        .section = "audio",
        .key = "volume",
        .menu_page = SettingPage::Sound,
        .menu_tier = SettingTier::Basic,
        .label = "Master Volume",
        .apply_mode = ApplyMode::Immediate,
        .help = "Master output volume",
        .default_float = 1.0F,
        .float_min = 0.0F,
        .float_max = 1.0F,
        .float_step = 0.05F,
        .unit = "%",
        .get_float = &GetFloatField<&Settings::volume>,
        .set_float = &SetFloatField<&Settings::volume>,
    },
    {
        .id = "audio.music_volume",
        .type = SettingType::FloatRange,
        .section = "audio",
        .key = "music_volume",
        .menu_page = SettingPage::Sound,
        .menu_tier = SettingTier::Basic,
        .label = "Music Volume",
        .apply_mode = ApplyMode::Immediate,
        .help = "Music (BGM / XA) volume",
        .default_float = 1.0F,
        .float_min = 0.0F,
        .float_max = 1.0F,
        .float_step = 0.05F,
        .unit = "%",
        .get_float = &GetFloatField<&Settings::music_volume>,
        .set_float = &SetFloatField<&Settings::music_volume>,
    },
    {
        .id = "audio.sfx_volume",
        .type = SettingType::FloatRange,
        .section = "audio",
        .key = "sfx_volume",
        .menu_page = SettingPage::Sound,
        .menu_tier = SettingTier::Basic,
        .label = "Effects Volume",
        .apply_mode = ApplyMode::Immediate,
        .help = "Sound effects volume",
        .default_float = 1.0F,
        .float_min = 0.0F,
        .float_max = 1.0F,
        .float_step = 0.05F,
        .unit = "%",
        .get_float = &GetFloatField<&Settings::sfx_volume>,
        .set_float = &SetFloatField<&Settings::sfx_volume>,
    },
    {
        .id = "audio.muted",
        .type = SettingType::Bool,
        .section = "audio",
        .key = "muted",
        .menu_page = SettingPage::Sound,
        .menu_tier = SettingTier::Basic,
        .label = "Mute",
        .apply_mode = ApplyMode::Immediate,
        .help = "Silence all audio output",
        .default_bool = false,
        .get_bool = &GetBoolField<&Settings::muted>,
        .set_bool = &SetBoolField<&Settings::muted>,
    },
    {
        .id = "audio.latency",
        .type = SettingType::Choice,
        .section = "audio",
        .key = "latency",
        .menu_page = SettingPage::Sound,
        .menu_tier = SettingTier::Advanced,
        .label = "Latency Target",
        .apply_mode = ApplyMode::Immediate,
        .help = "Audio output buffer latency target",
        .default_int = 1,
        .choices = kAudioLatencyChoices,
        .get_int = &GetIntField<&Settings::audio_latency_mode>,
        .set_int = &SetIntField<&Settings::audio_latency_mode>,
    },
#if BOF3_FEATURE_AUDIO_FILTERS
    {
        .id = "audio.low_pass",
        .type = SettingType::Bool,
        .section = "audio",
        .key = "low_pass",
        .menu_page = SettingPage::Sound,
        .menu_tier = SettingTier::Advanced,
        .label = "Low-Pass Filter",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Gentle analog-style low-pass filter on audio output",
        .default_bool = false,
        .get_bool = &GetBoolField<&Settings::audio_low_pass>,
        .set_bool = &SetBoolField<&Settings::audio_low_pass>,
    },
#endif
    {
        .id = "audio.device",
        .type = SettingType::String,
        .section = "audio",
        .key = "device",
        .menu_page = SettingPage::Sound,
        .menu_tier = SettingTier::Advanced,
        .label = "Output Device",
        .apply_mode = ApplyMode::Immediate,
        .help = "Audio playback device name (empty uses system default)",
        .has_dynamic_choices = true,
        .get_string = &GetStrField<&Settings::audio_device>,
        .set_string = &SetStrField<&Settings::audio_device>,
    },
    {
        .id = "audio.mute_output",
        .type = SettingType::Bool,
        .section = "audio",
        .key = "mute_output",
        .cli_flag = "--mute-audio",
        .cli_usage = "--mute-audio",
        .cli_group = "Settings",
        .menu_page = SettingPage::Developer,
        .menu_tier = SettingTier::Basic,
        .label = "Mute System Audio Output",
        .apply_mode = ApplyMode::Immediate,
        .help = "Mute system audio output while still running the SPU mixer and --audio-out "
                "([audio] mute_output)",
        .default_bool = false,
        .get_bool = &GetBoolField<&Settings::mute_output>,
        .set_bool = &SetBoolField<&Settings::mute_output>,
    },
    {
        .id = "audio.mute_on_focus_loss",
        .type = SettingType::Bool,
        .section = "audio",
        .key = "mute_on_focus_loss",
        .menu_page = SettingPage::Sound,
        .menu_tier = SettingTier::Advanced,
        .label = "Mute When Unfocused",
        .apply_mode = ApplyMode::Immediate,
        .help = "Mute audio when the window loses focus",
        .default_bool = false,
        .get_bool = &GetBoolField<&Settings::mute_on_focus_loss>,
        .set_bool = &SetBoolField<&Settings::mute_on_focus_loss>,
    },
    {
        .id = "audio.pause_on_focus_loss",
        .type = SettingType::Bool,
        .section = "audio",
        .key = "pause_on_focus_loss",
        .menu_page = SettingPage::Sound,
        .menu_tier = SettingTier::Advanced,
        .label = "Pause When Unfocused",
        .apply_mode = ApplyMode::Immediate,
        .help = "Pause simulation when the window loses focus",
        .default_bool = false,
        .get_bool = &GetBoolField<&Settings::pause_on_focus_loss>,
        .set_bool = &SetBoolField<&Settings::pause_on_focus_loss>,
    },
#if BOF3_FEATURE_FAST_FORWARD
    {
        .id = "gameplay.fast_forward_speed",
        .type = SettingType::Choice,
        .section = "gameplay",
        .key = "fast_forward_speed",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Basic,
        .label = "Fast-Forward Speed",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .config_as_int = true,
        .help = "Fast-forward speed multiplier (2, 3, 4, 8, 16, 32, or 0 for uncapped)",
        .default_int = static_cast<int>(kDefaultFastForwardSpeed),
        .choices = kFastForwardSpeedChoices,
        .get_int = &GetUIntField<&Settings::fast_forward_speed>,
        .set_int = &SetUIntField<&Settings::fast_forward_speed>,
        .normalize_int = &NormalizeFastForwardSpeedValue,
    },
#endif
#if BOF3_FEATURE_CHEATS
    {
        .id = "cheats.no_random_encounters",
        .type = SettingType::Bool,
        .section = "cheats",
        .key = "no_random_encounters",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Basic,
        .label = "No Random Encounters",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Disable random battles on the field and world map",
        .default_bool = false,
        .get_bool = &GetCheatBool<&CheatSettings::no_random_encounters>,
        .set_bool = &SetCheatBool<&CheatSettings::no_random_encounters>,
    },
#endif
#if BOF3_FEATURE_FAST_FORWARD
    {
        .id = "gameplay.fast_forward_mode",
        .type = SettingType::Choice,
        .section = "gameplay",
        .key = "fast_forward_mode",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Fast-Forward Mode",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Fast-forward activation mode (hold or toggle)",
        .default_int = 0,
        .choices = kFastForwardModeChoices,
        .get_int = &GetFastForwardModeInt,
        .set_int = &SetFastForwardModeInt,
    },
    {
        .id = "gameplay.mute_fast_forward",
        .type = SettingType::Bool,
        .section = "gameplay",
        .key = "mute_fast_forward",
        .menu_page = SettingPage::Sound,
        .menu_tier = SettingTier::Advanced,
        .label = "Mute on Fast-Forward",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Silence audio while fast-forwarding",
        .default_bool = false,
        .get_bool = &GetBoolField<&Settings::mute_fast_forward>,
        .set_bool = &SetBoolField<&Settings::mute_fast_forward>,
    },
#endif
#if BOF3_FEATURE_REWIND
    {
        .id = "gameplay.rewind_enabled",
        .type = SettingType::Bool,
        .section = "gameplay",
        .key = "rewind_enabled",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Rewind History",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Record periodic snapshots for live rewind",
        .default_bool = false,
        .get_bool = &GetBoolField<&Settings::rewind_enabled>,
        .set_bool = &SetBoolField<&Settings::rewind_enabled>,
    },
#endif
#if BOF3_FEATURE_CHEATS
    {
        .id = "cheats.exp_multiplier",
        .type = SettingType::IntRange,
        .section = "cheats",
        .key = "exp_multiplier",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "EXP Multiplier",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Battle experience point multiplier",
        .default_int = 1,
        .int_min = kMinCheatMultiplier,
        .int_max = kMaxCheatMultiplier,
        .int_step = 1,
        .unit = "x",
        .get_int = &GetCheatInt<&CheatSettings::exp_multiplier>,
        .set_int = &SetCheatInt<&CheatSettings::exp_multiplier>,
        .normalize_int = &NormalizeCheatMult,
    },
    {
        .id = "cheats.zenny_multiplier",
        .type = SettingType::IntRange,
        .section = "cheats",
        .key = "zenny_multiplier",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Zenny Multiplier",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Battle zenny reward multiplier",
        .default_int = 1,
        .int_min = kMinCheatMultiplier,
        .int_max = kMaxCheatMultiplier,
        .int_step = 1,
        .unit = "x",
        .get_int = &GetCheatInt<&CheatSettings::zenny_multiplier>,
        .set_int = &SetCheatInt<&CheatSettings::zenny_multiplier>,
        .normalize_int = &NormalizeCheatMult,
    },
    {
        .id = "cheats.drop_rate_multiplier",
        .type = SettingType::IntRange,
        .section = "cheats",
        .key = "drop_rate_multiplier",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Drop Rate Multiplier",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Battle item drop rate multiplier",
        .default_int = 1,
        .int_min = kMinCheatMultiplier,
        .int_max = kMaxCheatMultiplier,
        .int_step = 1,
        .unit = "x",
        .get_int = &GetCheatInt<&CheatSettings::drop_rate_multiplier>,
        .set_int = &SetCheatInt<&CheatSettings::drop_rate_multiplier>,
        .normalize_int = &NormalizeCheatMult,
    },
#endif
    {
        .id = "gameplay.suspend_on_quit",
        .type = SettingType::Bool,
        .section = "gameplay",
        .key = "suspend_on_quit",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Suspend and Resume on Quit",
        .apply_mode = ApplyMode::OnQuit,
        .vanilla_off = true,
        .help = "Save a suspend state on exit and resume on next launch",
        .default_bool = false,
        .get_bool = &GetBoolField<&Settings::suspend_on_quit>,
        .set_bool = &SetBoolField<&Settings::suspend_on_quit>,
    },
#if BOF3_FEATURE_CRASH_BACKUP
    {
        .id = "gameplay.crash_backup_minutes",
        .type = SettingType::IntRange,
        .section = "gameplay",
        .key = "crash_backup_minutes",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Crash Backup Interval",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Rolling crash-recovery backup interval in minutes (0 disables, default 0)",
        .default_int = 0,
        .int_min = 0,
        .int_max = 60,
        .int_step = 1,
        .unit = "min",
        .get_int = &GetIntField<&Settings::crash_backup_minutes>,
        .set_int = &SetIntField<&Settings::crash_backup_minutes>,
    },
#endif
#if BOF3_FEATURE_FAST_CD_LOAD
    {
        .id = "gameplay.fast_cd_load",
        .type = SettingType::Bool,
        .section = "gameplay",
        .key = "fast_cd_load",
        .cli_flag = "--fast-cd-load",
        .cli_usage = "--fast-cd-load",
        .cli_group = "Settings",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Fast CD Loading",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Accelerate non-streaming CD loads within the game's sector buffer limit "
                "([gameplay] fast_cd_load)",
        .default_bool = false,
        .get_bool = &GetBoolField<&Settings::fast_cd_load>,
        .set_bool = &SetBoolField<&Settings::fast_cd_load>,
    },
#endif
#if BOF3_FEATURE_FAST_STORY
    {
        .id = "gameplay.fast_story",
        .type = SettingType::Bool,
        .section = "gameplay",
        .key = "fast_story",
        .cli_flag = "--fast-story",
        .cli_usage = "--fast-story",
        .cli_group = "Settings",
        .save_in_bulk = false,
        .help = "Set Message Speed to Instant",
        .set_bool = [](Settings& settings, bool enabled)
        { settings.message_speed = enabled ? kInstantMessageSpeed : 1; },
    },
    {
        .id = "gameplay.message_speed",
        .type = SettingType::Choice,
        .section = "gameplay",
        .key = "message_speed",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Message Speed",
        .vanilla_off = true,
        .help = "Dialogue reveal speed (1x uses the in-game setting, 2x, 4x, or instant)",
        .default_int = 1,
        .choices = kMessageSpeedChoices,
        .get_int = &GetIntField<&Settings::message_speed>,
        .set_int = &SetIntField<&Settings::message_speed>,
    },
#endif
    {
        .id = "gameplay.intro_fade",
        .type = SettingType::Bool,
        .section = "gameplay",
        .key = "intro_fade",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Intro Fade-In",
        .apply_mode = ApplyMode::Restart,
        .vanilla_off = true,
        .help = "Smoothly fade in the first frame on launch",
        .default_bool = false,
        .get_bool = &GetBoolField<&Settings::intro_fade>,
        .set_bool = &SetBoolField<&Settings::intro_fade>,
    },
#if BOF3_FEATURE_BATTLE_FAST_FORWARD
    {
        .id = "gameplay.battle_fast_forward",
        .type = SettingType::Bool,
        .section = "gameplay",
        .key = "battle_fast_forward",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Battle Fast-Forward",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Speed up simulation automatically while in battle",
        .default_bool = false,
        .get_bool = &GetBoolField<&Settings::battle_fast_forward>,
        .set_bool = &SetBoolField<&Settings::battle_fast_forward>,
    },
#endif
#if BOF3_FEATURE_SKIP_LOGO
    {
        .id = "gameplay.skip_logo",
        .type = SettingType::Bool,
        .section = "gameplay",
        .key = "skip_logo",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Skip Logo Movie",
        .apply_mode = ApplyMode::Restart,
        .vanilla_off = true,
        .help = "Skip the startup publisher logo movie",
        .default_bool = false,
        .get_bool = &GetBoolField<&Settings::skip_logo>,
        .set_bool = &SetBoolField<&Settings::skip_logo>,
    },
#endif
#if BOF3_FEATURE_AUTO_SAVE_AREA
    {
        .id = "gameplay.auto_save_area",
        .type = SettingType::Bool,
        .section = "gameplay",
        .key = "auto_save_area",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Auto-Save on Area Change",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Automatically write an auto-save state when entering a new area",
        .default_bool = false,
        .get_bool = &GetBoolField<&Settings::auto_save_area>,
        .set_bool = &SetBoolField<&Settings::auto_save_area>,
    },
#endif
    {
        .id = "gameplay.developer_mode",
        .type = SettingType::Bool,
        .section = "gameplay",
        .key = "developer_mode",
        .cli_flag = "--dev",
        .cli_usage = "--dev",
        .cli_group = "Developer",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Advanced,
        .label = "Developer Mode",
        .apply_mode = ApplyMode::Immediate,
        .help = "Reveal the Developer tab and enable the debug console",
        .default_bool = false,
        .get_bool = &GetBoolField<&Settings::developer_mode>,
        .set_bool = &SetBoolField<&Settings::developer_mode>,
    },
    {
        .id = "gameplay.glyph_style",
        .type = SettingType::Choice,
        .section = "gameplay",
        .key = "glyph_style",
        .menu_page = SettingPage::Controls,
        .menu_tier = SettingTier::Basic,
        .label = "Button Glyphs",
        .apply_mode = ApplyMode::Immediate,
        .help = "Controller button icon style",
        .default_int = 0,
        .choices = kGlyphStyleChoices,
        .get_int = &GetIntField<&Settings::glyph_style>,
        .set_int = &SetIntField<&Settings::glyph_style>,
    },
#if BOF3_FEATURE_CHEATS
    {
        .id = "gameplay.turbo_confirm",
        .type = SettingType::Bool,
        .section = "gameplay",
        .key = "turbo_confirm",
        .menu_page = SettingPage::Controls,
        .menu_tier = SettingTier::Basic,
        .label = "Turbo Confirm",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Rapid-fire confirm button while held",
        .default_bool = false,
        .get_bool = &GetBoolField<&Settings::turbo_confirm>,
        .set_bool = &SetBoolField<&Settings::turbo_confirm>,
    },
#endif
    {
        .id = "saves.card1",
        .type = SettingType::String,
        .section = "saves",
        .key = "card1",
        .menu_page = SettingPage::None,
        .apply_mode = ApplyMode::Immediate,
        .help = "Memory card image file name for Slot 1",
        .default_string = "card1.mcr",
        .get_string = &GetStrField<&Settings::memcard_slot1>,
        .set_string = &SetStrField<&Settings::memcard_slot1>,
    },
    {
        .id = "saves.card2",
        .type = SettingType::String,
        .section = "saves",
        .key = "card2",
        .menu_page = SettingPage::None,
        .apply_mode = ApplyMode::Immediate,
        .help = "Memory card image file name for Slot 2",
        .default_string = "card2.mcr",
        .get_string = &GetStrField<&Settings::memcard_slot2>,
        .set_string = &SetStrField<&Settings::memcard_slot2>,
    },
    {
        .id = "radial.slot_1",
        .type = SettingType::String,
        .section = "radial",
        .key = "slot_1",
        .menu_page = SettingPage::None,
        .label = "Radial North (1)",
        .apply_mode = ApplyMode::Immediate,
        .help = "Command assigned to radial menu wedge 1 (North)",
        .default_string = "save",
        .has_dynamic_choices = true,
        .get_string = &GetRadialSlot<0>,
        .set_string = &SetRadialSlot<0>,
    },
    {
        .id = "radial.slot_2",
        .type = SettingType::String,
        .section = "radial",
        .key = "slot_2",
        .menu_page = SettingPage::None,
        .label = "Radial North-East (2)",
        .apply_mode = ApplyMode::Immediate,
        .help = "Command assigned to radial menu wedge 2 (North-East)",
        .default_string = "load",
        .has_dynamic_choices = true,
        .get_string = &GetRadialSlot<1>,
        .set_string = &SetRadialSlot<1>,
    },
    {
        .id = "radial.slot_3",
        .type = SettingType::String,
        .section = "radial",
        .key = "slot_3",
        .menu_page = SettingPage::None,
        .label = "Radial South-East (3)",
        .apply_mode = ApplyMode::Immediate,
        .help = "Command assigned to radial menu wedge 3 (South-East)",
        .default_string = "rewind",
        .has_dynamic_choices = true,
        .get_string = &GetRadialSlot<2>,
        .set_string = &SetRadialSlot<2>,
    },
    {
        .id = "radial.slot_4",
        .type = SettingType::String,
        .section = "radial",
        .key = "slot_4",
        .menu_page = SettingPage::None,
        .label = "Radial South (4)",
        .apply_mode = ApplyMode::Immediate,
        .help = "Command assigned to radial menu wedge 4 (South)",
        .default_string = "fast_forward",
        .has_dynamic_choices = true,
        .get_string = &GetRadialSlot<3>,
        .set_string = &SetRadialSlot<3>,
    },
    {
        .id = "radial.slot_5",
        .type = SettingType::String,
        .section = "radial",
        .key = "slot_5",
        .menu_page = SettingPage::None,
        .label = "Radial South-West (5)",
        .apply_mode = ApplyMode::Immediate,
        .help = "Command assigned to radial menu wedge 5 (South-West)",
        .default_string = "fast_story",
        .has_dynamic_choices = true,
        .get_string = &GetRadialSlot<4>,
        .set_string = &SetRadialSlot<4>,
    },
    {
        .id = "radial.slot_6",
        .type = SettingType::String,
        .section = "radial",
        .key = "slot_6",
        .menu_page = SettingPage::None,
        .label = "Radial North-West (6)",
        .apply_mode = ApplyMode::Immediate,
        .help = "Command assigned to radial menu wedge 6 (North-West)",
        .default_string = "menu",
        .has_dynamic_choices = true,
        .get_string = &GetRadialSlot<5>,
        .set_string = &SetRadialSlot<5>,
    },
});

struct DynamicProviderSlot
{
    std::string_view id;
    DynamicChoicesProvider provider = nullptr;
};

constexpr std::size_t kMaxDynamicProviders = 16U;
std::array<DynamicProviderSlot, kMaxDynamicProviders> s_dynamic_providers{};
std::size_t s_dynamic_provider_count = 0U;

}

std::span<const SettingSpec> SettingsTable() noexcept
{
    return kSettingsTable;
}

namespace
{
template <typename Pred> const SettingSpec* FindSpec(Pred pred) noexcept
{
    const auto it = std::ranges::find_if(kSettingsTable, pred);
    return it == kSettingsTable.end() ? nullptr : &*it;
}
} // namespace

const SettingSpec* FindSetting(std::string_view id) noexcept
{
    return FindSpec([id](const SettingSpec& s) { return s.id == id; });
}

const SettingSpec* FindSettingByKey(std::string_view section, std::string_view key) noexcept
{
    return FindSpec([section, key](const SettingSpec& s)
                    { return s.section == section && s.key == key; });
}

const SettingSpec* FindSettingByCliFlag(std::string_view cli_flag) noexcept
{
    return cli_flag.empty()
               ? nullptr
               : FindSpec([cli_flag](const SettingSpec& s) { return s.cli_flag == cli_flag; });
}

namespace
{
void ResetVanillaSetting(const SettingSpec& spec, Settings& settings) noexcept
{
    if (spec.type == SettingType::Bool && spec.set_bool != nullptr)
    {
        spec.set_bool(settings, false);
    }
    else if ((spec.type == SettingType::IntRange || spec.type == SettingType::Choice) &&
             spec.set_int != nullptr)
    {
        const int off_val =
            (spec.type == SettingType::IntRange && spec.int_min == 0) ? 0 : spec.default_int;
        spec.set_int(settings, off_val);
    }
    else if (spec.type == SettingType::FloatRange && spec.set_float != nullptr)
    {
        spec.set_float(settings, spec.default_float);
    }
    else if (spec.type == SettingType::String && spec.set_string != nullptr)
    {
        spec.set_string(settings, spec.default_string);
    }
}
}

namespace
{
bool MatchesLookPreset(const Settings& s, const LookPresetSpec& p) noexcept
{
    const bool scale_ok = s.texture_scale == p.texture_scale &&
                          (p.texture_scale == 0 || s.texture_scale_algo == p.texture_scale_algo);
    const bool render_ok = s.internal_res == p.internal_res && s.aspect_mode == p.aspect_mode &&
                           s.aa_mode == p.aa_mode && scale_ok;
    const bool sampling_ok =
        s.tex_3d_filter == p.tex_3d_filter && s.present_shader == p.present_shader;
    const bool effects_ok =
        s.post_aa_mode == p.post_aa_mode && s.display_effect == p.display_effect;
    const bool color_ok = s.dither_mode == p.dither_mode && s.color_24bit == p.color_24bit;
    return render_ok && sampling_ok && effects_ok && color_ok &&
           s.chroma_smooth == p.chroma_smooth && s.linear_filter == p.linear_filter;
}
}

void ApplyLookPreset(Settings& settings, int preset) noexcept
{
    if (preset < 0 || static_cast<std::size_t>(preset) >= kLookPresets.size())
    {
        return;
    }
    const LookPresetSpec& p = kLookPresets[static_cast<std::size_t>(preset)];
    settings.internal_res = p.internal_res;
    settings.aspect_mode = p.aspect_mode;
    settings.aa_mode = p.aa_mode;
    settings.texture_scale = p.texture_scale;
    settings.texture_scale_algo = p.texture_scale_algo;
    settings.tex_3d_filter = p.tex_3d_filter;
    settings.present_shader = p.present_shader;
    settings.post_aa_mode = p.post_aa_mode;
    settings.display_effect = p.display_effect;
    settings.dither_mode = p.dither_mode;
    settings.color_24bit = p.color_24bit;
    settings.chroma_smooth = p.chroma_smooth;
    settings.linear_filter = p.linear_filter;
}

int DetectLookPreset(const Settings& settings) noexcept
{
    for (std::size_t i = 0; i < kLookPresets.size(); ++i)
    {
        if (MatchesLookPreset(settings, kLookPresets[i]))
        {
            return static_cast<int>(i);
        }
    }
    return static_cast<int>(LookPreset::Custom);
}

void ApplyVanillaSettings(Settings& settings) noexcept
{
    for (const SettingSpec& spec : kSettingsTable)
    {
        if (spec.vanilla_off)
        {
            ResetVanillaSetting(spec, settings);
        }
    }
}

int ChoiceIndexForValue(const SettingSpec& spec, int value) noexcept
{
    const auto it =
        std::ranges::find_if(spec.choices, [value](const auto& c) { return c.value == value; });
    return it == spec.choices.end() ? 0 : static_cast<int>(it - spec.choices.begin());
}

int ChoiceValueForIndex(const SettingSpec& spec, int index) noexcept
{
    if (spec.choices.empty())
    {
        return spec.default_int;
    }
    const auto idx = (index >= 0 && static_cast<std::size_t>(index) < spec.choices.size())
                         ? static_cast<std::size_t>(index)
                         : 0U;
    return spec.choices[idx].value;
}

std::string_view ChoiceConfigName(const SettingSpec& spec, int value) noexcept
{
    if (spec.choices.empty())
    {
        return {};
    }
    const int idx = ChoiceIndexForValue(spec, value);
    return spec.choices[static_cast<std::size_t>(idx)].config_name;
}

namespace
{
std::string FormatSettingDefault(const SettingSpec& spec)
{
    switch (spec.type)
    {
    case SettingType::Bool:
        return spec.default_bool ? "true" : "false";
    case SettingType::Choice:
        return spec.config_as_int ? std::to_string(spec.default_int)
                                  : std::format("\"{}\"", ChoiceConfigName(spec, spec.default_int));
    case SettingType::IntRange:
        return std::to_string(spec.default_int);
    case SettingType::FloatRange:
        return std::format("{:.1f}", spec.default_float);
    case SettingType::String:
    case SettingType::Path:
        return std::format("\"{}\"", spec.default_string);
    }
    return {};
}
}

void RegisterDynamicChoices(std::string_view setting_id, DynamicChoicesProvider provider) noexcept
{
    for (std::size_t i = 0U; i < s_dynamic_provider_count; ++i)
    {
        if (s_dynamic_providers[i].id == setting_id)
        {
            s_dynamic_providers[i].provider = provider;
            return;
        }
    }
    if (s_dynamic_provider_count < kMaxDynamicProviders)
    {
        s_dynamic_providers[s_dynamic_provider_count++] = {.id = setting_id, .provider = provider};
    }
}

std::vector<DynamicChoice> ResolveDynamicChoices(const SettingSpec& spec)
{
    for (std::size_t i = 0U; i < s_dynamic_provider_count; ++i)
    {
        if (s_dynamic_providers[i].id == spec.id && s_dynamic_providers[i].provider != nullptr)
        {
            return s_dynamic_providers[i].provider();
        }
    }
    return {};
}

std::string FormatSettingsTomlMarkdown()
{
    std::vector<std::string_view> sections;
    for (const SettingSpec& spec : kSettingsTable)
    {
        if (std::ranges::find(sections, spec.section) == sections.end())
        {
            sections.push_back(spec.section);
        }
    }
    std::string out = "```toml\n";
    bool first_section = true;
    for (const std::string_view section : sections)
    {
        if (!first_section)
        {
            out += '\n';
        }
        first_section = false;
        out += std::format("[{}]\n", section);
        for (const SettingSpec& spec : kSettingsTable)
        {
            if (spec.section == section && spec.id != "gameplay.fast_story")
            {
                out +=
                    std::format("{} = {}  # {}\n", spec.key, FormatSettingDefault(spec), spec.help);
            }
        }
    }
    out += "```";
    return out;
}

}
