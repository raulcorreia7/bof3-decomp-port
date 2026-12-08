#include "engine/sim_setup.h"

#include "core/strings.h"
#include <toml++/toml.hpp>

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace engine
{
namespace
{

void ReadIntField(const toml::table& table, const char* key, std::int32_t& dst)
{
    if (const auto val = table[key].value<std::int64_t>())
    {
        dst = static_cast<std::int32_t>(*val);
    }
}

void ReadStringField(const toml::table& table, const char* key, std::string& dst)
{
    if (const auto val = table[key].value<std::string>())
    {
        dst = core::LowerAscii(*val);
    }
}

void ReadPartyField(const toml::table& table, std::vector<std::uint8_t>& out)
{
    out.clear();
    if (const auto* arr = table["party"].as_array())
    {
        for (const toml::node& item : *arr)
        {
            if (const auto id = item.value<std::int64_t>())
            {
                out.push_back(static_cast<std::uint8_t>(*id));
            }
        }
    }
    else if (const auto lead = table["lead"].value<std::int64_t>())
    {
        out.push_back(static_cast<std::uint8_t>(*lead));
    }
}

} // namespace

bool SimSetup::Active() const noexcept
{
    return area >= 0 || scenario >= 0 || battle_group >= 0 || magic >= 0 || menu >= 0 ||
           level >= 0 || zenny >= 0 || !party.empty() || !inventory.empty() || !counters.empty() ||
           !video_mode.empty() || has_rng_seed;
}

bool LoadSimSetupToml(const std::filesystem::path& path, SimSetup& out, std::string& error)
{
    error.clear();
    out = SimSetup{};
    const toml::parse_result parsed = toml::parse_file(path.string());
    if (!parsed)
    {
        error = std::string(parsed.error().description());
        return false;
    }
    const toml::table& table = parsed.table();
    ReadIntField(table, "area", out.area);
    ReadIntField(table, "area_x", out.area_x);
    ReadIntField(table, "area_y", out.area_y);
    ReadIntField(table, "area_facing", out.area_facing);
    ReadIntField(table, "scenario", out.scenario);
    ReadIntField(table, "battle_group", out.battle_group);
    ReadIntField(table, "magic", out.magic);
    ReadIntField(table, "menu", out.menu);
    ReadIntField(table, "level", out.level);
    ReadIntField(table, "zenny", out.zenny);
    ReadPartyField(table, out.party);
    ReadStringField(table, "inventory", out.inventory);
    ReadStringField(table, "counters", out.counters);
    ReadStringField(table, "video_mode", out.video_mode);
    if (const auto seed = table["rng_seed"].value<std::int64_t>())
    {
        out.rng_seed = static_cast<std::uint32_t>(*seed);
        out.has_rng_seed = true;
    }
    return true;
}

} // namespace engine
