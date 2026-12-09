#pragma once

#include "engine/options.h"

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace engine
{

enum class SettingType : std::uint8_t
{
    Bool,
    Choice,
    IntRange,
    FloatRange,
    String,
    Path,
};

enum class SettingPage : std::uint8_t
{
    None,
    Game,
    Display,
    Sound,
    Controls,
    Developer,
};

enum class SettingTier : std::uint8_t
{
    Basic,
    Advanced,
};

enum class ApplyMode : std::uint8_t
{
    Immediate,
    Restart,
    OnQuit,
};

struct ChoiceOption
{
    std::string_view config_name{};
    std::string_view label{};
    int value = 0;
};

struct DynamicChoice
{
    std::string config_name;
    std::string label;
};

using DynamicChoicesProvider = std::vector<DynamicChoice> (*)();

struct SettingSpec
{
    std::string_view id{};
    SettingType type = SettingType::Bool;
    std::string_view section{};
    std::string_view key{};
    std::string_view cli_flag{};
    std::string_view cli_usage{};
    std::string_view cli_group{};
    SettingPage menu_page = SettingPage::None;
    SettingTier menu_tier = SettingTier::Basic;
    std::string_view label{};
    ApplyMode apply_mode = ApplyMode::Immediate;
    bool vanilla_off = false;
    bool needs_refactored_game = false;
    bool save_in_bulk = true;
    bool config_as_int = false;
    std::string_view help{};

    bool default_bool = false;
    int default_int = 0;
    float default_float = 0.0F;
    std::string_view default_string{};
    bool has_dynamic_choices = false;
    int int_min = 0;
    int int_max = 0;
    int int_step = 1;
    float float_min = 0.0F;
    float float_max = 1.0F;
    float float_step = 0.05F;
    std::string_view unit{};
    std::span<const ChoiceOption> choices{};

    bool (*get_bool)(const Settings&) = nullptr;
    void (*set_bool)(Settings&, bool) = nullptr;
    int (*get_int)(const Settings&) = nullptr;
    void (*set_int)(Settings&, int) = nullptr;
    float (*get_float)(const Settings&) = nullptr;
    void (*set_float)(Settings&, float) = nullptr;
    std::string (*get_string)(const Settings&) = nullptr;
    void (*set_string)(Settings&, std::string_view) = nullptr;
    int (*normalize_int)(std::int64_t) = nullptr;
};

[[nodiscard]] std::span<const SettingSpec> SettingsTable() noexcept;

[[nodiscard]] const SettingSpec* FindSetting(std::string_view id) noexcept;

[[nodiscard]] const SettingSpec* FindSettingByKey(std::string_view section,
                                                  std::string_view key) noexcept;

[[nodiscard]] const SettingSpec* FindSettingByCliFlag(std::string_view cli_flag) noexcept;

enum class LookPreset : int
{
    Faithful = 0,
    Crisp = 1,
    Smooth = 2,
    Crt = 3,
    ModernHd = 4,
    Custom = 5,
};

void ApplyLookPreset(Settings& settings, int preset) noexcept;

[[nodiscard]] int DetectLookPreset(const Settings& settings) noexcept;

void ApplyVanillaSettings(Settings& settings) noexcept;

[[nodiscard]] int ChoiceIndexForValue(const SettingSpec& spec, int value) noexcept;

[[nodiscard]] int ChoiceValueForIndex(const SettingSpec& spec, int index) noexcept;

[[nodiscard]] std::string_view ChoiceConfigName(const SettingSpec& spec, int value) noexcept;

void RegisterDynamicChoices(std::string_view setting_id, DynamicChoicesProvider provider) noexcept;

[[nodiscard]] std::vector<DynamicChoice> ResolveDynamicChoices(const SettingSpec& spec);

[[nodiscard]] std::string FormatSettingsTomlMarkdown();

}
