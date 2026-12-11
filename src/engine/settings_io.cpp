#include "core/fs.h"
#include "core/log.h"
#include "core/math.h"
#include "core/strings.h"
#include "engine/options.h"
#include "engine/settings_table.h"

#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <optional>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

#define TOML_EXCEPTIONS 0
#include <toml++/toml.hpp>

namespace engine
{
namespace
{

int MatchChoiceString(std::string_view lower, const SettingSpec& spec)
{
#if BOF3_FEATURE_VIDEO_FILTERS
    if (spec.id == "video.filter" && lower == "linear")
    {
        return 1;
    }
#endif
#if BOF3_FEATURE_WIDESCREEN
    if (spec.id == "video.aspect")
    {
        if (lower == "native")
        {
            return 1;
        }
        if (lower == "stretch")
        {
            return 2;
        }
    }
#endif
    for (const ChoiceOption& opt : spec.choices)
    {
        if (opt.config_name == lower)
        {
            return opt.value;
        }
    }
    return spec.default_int;
}

int MatchChoiceInt(std::int64_t raw, const SettingSpec& spec)
{
    if (spec.normalize_int != nullptr)
    {
        return spec.normalize_int(raw);
    }
    for (const ChoiceOption& opt : spec.choices)
    {
        if (opt.value == raw)
        {
            return opt.value;
        }
    }
    return spec.default_int;
}

int ParseChoiceFromSpec(toml::node_view<const toml::node> node, const SettingSpec& spec)
{
    if (const auto text = node.value<std::string>())
    {
        return MatchChoiceString(core::LowerAscii(core::TrimAscii(*text)), spec);
    }
    if (const auto raw = node.value<std::int64_t>())
    {
        return MatchChoiceInt(*raw, spec);
    }
    return spec.default_int;
}

int NormalizedIntValue(std::int64_t raw, const SettingSpec& spec)
{
    if (spec.normalize_int != nullptr)
    {
        return spec.normalize_int(raw);
    }
    return static_cast<int>(core::Clamp<std::int64_t>(raw, spec.int_min, spec.int_max));
}

void ReadStringOrPathFromToml(toml::node_view<const toml::node> node, const SettingSpec& spec,
                              Settings& out)
{
    if (spec.set_string != nullptr)
    {
        if (const auto text = node.value<std::string>())
        {
            spec.set_string(out, *text);
        }
    }
}

void ReadSettingFromToml(const toml::table& table, const SettingSpec& spec, Settings& out)
{
    const auto node = table[spec.section][spec.key];
    if (!node)
    {
        return;
    }
    if (spec.type == SettingType::Bool && spec.set_bool != nullptr)
    {
        spec.set_bool(out, node.value_or(spec.default_bool));
    }
    else if (spec.type == SettingType::Choice && spec.set_int != nullptr)
    {
        spec.set_int(out, ParseChoiceFromSpec(node, spec));
    }
    else if (spec.type == SettingType::IntRange && spec.set_int != nullptr)
    {
        spec.set_int(out, NormalizedIntValue(node.value_or<std::int64_t>(spec.default_int), spec));
    }
    else if (spec.type == SettingType::FloatRange && spec.set_float != nullptr)
    {
        const float raw =
            static_cast<float>(node.value_or(static_cast<double>(spec.default_float)));
        spec.set_float(out, core::Clamp(raw, spec.float_min, spec.float_max));
    }
    else if (spec.type == SettingType::String || spec.type == SettingType::Path)
    {
        ReadStringOrPathFromToml(node, spec, out);
    }
}

toml::table& SubTable(toml::table& table, std::string_view name)
{
    if (!table[name].is_table())
    {
        table.insert_or_assign(name, toml::table{});
    }
    return *table[name].as_table();
}

void WriteChoiceToToml(toml::table& section, const SettingSpec& spec, const Settings& settings)
{
    int value = spec.get_int(settings);
    if (spec.normalize_int != nullptr)
    {
        value = spec.normalize_int(value);
    }
    if (spec.config_as_int)
    {
        section.insert_or_assign(spec.key, static_cast<std::int64_t>(value));
    }
    else
    {
        section.insert_or_assign(spec.key, ChoiceConfigName(spec, value));
    }
}

void WriteSettingToToml(toml::table& table, const SettingSpec& spec, const Settings& settings)
{
    toml::table& section = SubTable(table, spec.section);
    if (spec.type == SettingType::Bool && spec.get_bool != nullptr)
    {
        section.insert_or_assign(spec.key, spec.get_bool(settings));
    }
    else if (spec.type == SettingType::Choice && spec.get_int != nullptr)
    {
        WriteChoiceToToml(section, spec, settings);
    }
    else if (spec.type == SettingType::IntRange && spec.get_int != nullptr)
    {
        const int value = NormalizedIntValue(spec.get_int(settings), spec);
        section.insert_or_assign(spec.key, static_cast<std::int64_t>(value));
    }
    else if (spec.type == SettingType::FloatRange && spec.get_float != nullptr)
    {
        const float value = core::Clamp(spec.get_float(settings), spec.float_min, spec.float_max);
        section.insert_or_assign(spec.key, static_cast<double>(value));
    }
    else if ((spec.type == SettingType::String || spec.type == SettingType::Path) &&
             spec.get_string != nullptr)
    {
        section.insert_or_assign(spec.key, spec.get_string(settings));
    }
}

template <typename Fn> bool UpdateSettingsFile(const std::filesystem::path& file, Fn&& mutate)
{
    if (file.empty())
    {
        return false;
    }
    toml::table table;
    std::error_code ec;
    if (std::filesystem::exists(file, ec))
    {
        toml::parse_result parsed = toml::parse_file(file.string());
        if (!parsed)
        {
            core::Log::Warn(
                "settings",
                "\"{}\" is malformed; leaving it untouched, so this change is not saved",
                file.string());
            return false;
        }
        table = std::move(parsed).table();
    }
    std::forward<Fn>(mutate)(table);
    std::ostringstream out;
    out << table << '\n';
    const std::string text = out.str();
    const std::span<const std::uint8_t> bytes(reinterpret_cast<const std::uint8_t*>(text.data()),
                                              text.size());
    std::string error;
    if (!core::WriteFileAtomic(file, bytes, &error))
    {
        core::Log::Warn("settings", "cannot write \"{}\": {}; the setting is not saved",
                        file.string(), error);
        return false;
    }
    return true;
}

bool SetAssignmentError(std::string* error_out, std::string message)
{
    if (error_out != nullptr)
    {
        *error_out = std::move(message);
    }
    return false;
}

bool AssignChoiceIntValue(const SettingSpec& spec, std::int64_t num, std::string_view trimmed,
                          Settings& settings, std::string* error_out)
{
    if (spec.normalize_int != nullptr)
    {
        spec.set_int(settings, spec.normalize_int(num));
        return true;
    }
    for (const ChoiceOption& opt : spec.choices)
    {
        if (opt.value == num)
        {
            spec.set_int(settings, opt.value);
            return true;
        }
    }
    return SetAssignmentError(error_out,
                              std::format(R"(invalid choice "{}" for "{}")", trimmed, spec.id));
}

bool AssignChoiceValue(const SettingSpec& spec, std::string_view trimmed, Settings& settings,
                       std::string* error_out)
{
    std::int64_t num = 0;
    const auto [ptr, ec] = std::from_chars(trimmed.data(), trimmed.data() + trimmed.size(), num);
    if (ec == std::errc{} && ptr == trimmed.data() + trimmed.size())
    {
        return AssignChoiceIntValue(spec, num, trimmed, settings, error_out);
    }
    const std::string lower = core::LowerAscii(trimmed);
    for (const ChoiceOption& opt : spec.choices)
    {
        if (core::LowerAscii(opt.config_name) == lower || core::LowerAscii(opt.label) == lower)
        {
            spec.set_int(settings, opt.value);
            return true;
        }
    }
    return SetAssignmentError(error_out,
                              std::format(R"(unknown choice "{}" for "{}")", trimmed, spec.id));
}

bool AssignScalarValue(const SettingSpec& spec, std::string_view trimmed, Settings& settings,
                       std::string* error_out)
{
    if (spec.type == SettingType::Bool && spec.set_bool != nullptr)
    {
        const auto parsed = ParseBoolText(trimmed);
        if (!parsed)
        {
            return SetAssignmentError(
                error_out, std::format(R"(invalid boolean "{}" for "{}")", trimmed, spec.id));
        }
        spec.set_bool(settings, *parsed);
        return true;
    }
    if (spec.type == SettingType::IntRange && spec.set_int != nullptr)
    {
        std::int64_t num = 0;
        const auto [ptr, ec] =
            std::from_chars(trimmed.data(), trimmed.data() + trimmed.size(), num);
        if (ec != std::errc{} || ptr != trimmed.data() + trimmed.size())
        {
            return SetAssignmentError(
                error_out,
                std::format(R"(expected integer for "{}" (got "{}"))", spec.id, trimmed));
        }
        spec.set_int(settings, NormalizedIntValue(num, spec));
        return true;
    }
    const std::string copy(trimmed);
    char* end = nullptr;
    const float val = std::strtof(copy.c_str(), &end);
    if (copy.empty() || end != copy.c_str() + copy.size() || spec.set_float == nullptr)
    {
        return SetAssignmentError(
            error_out, std::format(R"(expected number for "{}" (got "{}"))", spec.id, trimmed));
    }
    spec.set_float(settings, core::Clamp(val, spec.float_min, spec.float_max));
    return true;
}

bool SameSettingValue(const SettingSpec& spec, const Settings& lhs, const Settings& rhs)
{
    toml::table lhs_table;
    toml::table rhs_table;
    WriteSettingToToml(lhs_table, spec, lhs);
    WriteSettingToToml(rhs_table, spec, rhs);
    return lhs_table == rhs_table;
}

bool KeepsLaunchOverride(const SettingSpec& spec, const Settings& settings,
                         const LaunchOverrides* overrides)
{
    return overrides != nullptr && !SameSettingValue(spec, overrides->file, overrides->launch) &&
           SameSettingValue(spec, settings, overrides->launch);
}

void MigrateLegacyPostFilter(const toml::table& table, Settings& out)
{
    const auto video = table["video"];
    if (video["post_aa"] || video["display_effect"] || !video["post_filter"])
    {
        return;
    }

    struct LegacyPost
    {
        std::string_view name;
        int aa;
        int effect;
    };

    constexpr std::array<LegacyPost, 10> kLegacy = {{
        {"none", 0, 0},
        {"fxaa", 1, 0},
        {"crt", 0, 1},
        {"fxaa_crt", 1, 1},
        {"smaa", 2, 0},
        {"crt_heavy", 0, 2},
        {"ntsc", 0, 3},
        {"lcd", 0, 4},
        {"smaa_crt", 2, 1},
        {"smaa_crt_heavy", 2, 2},
    }};
    if (const auto s = video["post_filter"].value<std::string_view>(); s.has_value())
    {
        const std::string lower = core::LowerAscii(*s);
        for (const LegacyPost& entry : kLegacy)
        {
            if (entry.name == lower)
            {
                out.post_aa_mode = entry.aa;
                out.display_effect = entry.effect;
                return;
            }
        }
        return;
    }
    if (const auto v = video["post_filter"].value<std::int64_t>();
        v.has_value() && *v >= 0 && static_cast<std::size_t>(*v) < kLegacy.size())
    {
        const LegacyPost& entry = kLegacy[static_cast<std::size_t>(*v)];
        out.post_aa_mode = entry.aa;
        out.display_effect = entry.effect;
    }
}

}

Settings ReadSettings(const std::filesystem::path& file)
{
    std::error_code ec;
    if (file.empty() || !std::filesystem::exists(file, ec))
    {
        return {};
    }

    toml::parse_result parsed = toml::parse_file(file.string());
    if (!parsed)
    {
        const std::string reason(parsed.error().description());
        core::Log::Warn("settings", "cannot read \"{}\": {}; using the defaults", file.string(),
                        reason);
        return {};
    }
    const toml::table& table = parsed.table();
    Settings out;
    for (const SettingSpec& spec : SettingsTable())
    {
        ReadSettingFromToml(table, spec, out);
    }
    MigrateLegacyPostFilter(table, out);
#if BOF3_FEATURE_HUD
    if (!table["video"]["metrics_hud_mode"].value<std::int64_t>().has_value())
    {
        out.metrics_hud_mode = out.show_fps ? 1 : 0;
    }
    out.show_fps = (out.metrics_hud_mode > 0);
#endif
    return out;
}

bool SaveDiscSetting(const std::filesystem::path& file, const std::filesystem::path& disc)
{
    return !disc.empty() &&
           UpdateSettingsFile(
               file, [&](toml::table& table)
               { SubTable(table, "disc").insert_or_assign("path", disc.generic_string()); });
}

bool SaveWindowSize(const std::filesystem::path& file, unsigned width, unsigned height)
{
    return width != 0 && height != 0 &&
           UpdateSettingsFile(
               file,
               [&](toml::table& table)
               {
                   toml::table& window = SubTable(table, "window");
                   window.insert_or_assign("width", static_cast<std::int64_t>(width));
                   window.insert_or_assign("height", static_cast<std::int64_t>(height));
               });
}

bool SaveSettings(const std::filesystem::path& file, const Settings& settings,
                  const LaunchOverrides* overrides)
{
    Settings normalized = settings;
    constexpr int kMaxHudMode = 2;
    const int hud_mode = (normalized.metrics_hud_mode == 0 && normalized.show_fps)
                             ? 1
                             : core::Clamp(normalized.metrics_hud_mode, 0, kMaxHudMode);
    normalized.metrics_hud_mode = hud_mode;
    normalized.show_fps = (hud_mode > 0);
    return UpdateSettingsFile(file,
                              [&](toml::table& table)
                              {
                                  SubTable(table, "gameplay").erase("fast_story");
                                  for (const SettingSpec& spec : SettingsTable())
                                  {
                                      if (spec.save_in_bulk &&
                                          !KeepsLaunchOverride(spec, normalized, overrides))
                                      {
                                          WriteSettingToToml(table, spec, normalized);
                                      }
                                  }
                              });
}

bool UpdateConfigSection(const std::filesystem::path& file, std::string_view section,
                         std::string_view section_toml)
{
    toml::parse_result parsed_section = toml::parse(section_toml);
    if (!parsed_section)
    {
        return false;
    }
    toml::table section_table = std::move(parsed_section).table();
    return UpdateSettingsFile(file, [&](toml::table& table)
                              { table.insert_or_assign(section, std::move(section_table)); });
}

bool ApplySettingAssignment(Settings& settings, std::string_view assignment, std::string* error_out)
{
    const std::size_t eq = assignment.find('=');
    if (eq == std::string_view::npos)
    {
        return SetAssignmentError(error_out,
                                  std::format(R"(expected KEY=VALUE (got "{}"))", assignment));
    }
    const std::string_view key = core::TrimAscii(assignment.substr(0U, eq));
    const std::string_view raw_val = assignment.substr(eq + 1U);
    const std::string_view trimmed = core::TrimAscii(raw_val);
    const SettingSpec* spec = FindSetting(key);
    if (spec == nullptr)
    {
        return SetAssignmentError(error_out, std::format(R"(unknown setting "{}")", key));
    }
    if (spec->type == SettingType::Choice && spec->set_int != nullptr)
    {
        return AssignChoiceValue(*spec, trimmed, settings, error_out);
    }
    if ((spec->type == SettingType::String || spec->type == SettingType::Path) &&
        spec->set_string != nullptr)
    {
        spec->set_string(settings, std::string(raw_val));
        return true;
    }
    return AssignScalarValue(*spec, trimmed, settings, error_out);
}

bool ApplyCliSettingOverrides(const Options& options, Settings& settings, std::string* error_out)
{
    bool ok = true;
    if (options.fullscreen_override.has_value())
    {
        settings.fullscreen = *options.fullscreen_override;
    }
    if (options.mute_audio)
    {
        settings.mute_output = true;
    }
    for (const std::string& assignment : options.set_overrides)
    {
        std::string err;
        if (!ApplySettingAssignment(settings, assignment, &err))
        {
            if (error_out != nullptr)
            {
                *error_out = err;
            }
            ok = false;
        }
    }
    settings.show_fps = (settings.metrics_hud_mode > 0);
    return ok;
}

}
