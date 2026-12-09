#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace sim
{

struct SimSetup
{
    std::int32_t area = -1;
    std::int32_t area_x = -1;
    std::int32_t area_y = -1;
    std::int32_t area_facing = 0;
    std::int32_t scenario = -1;
    std::int32_t battle_group = -1;
    std::int32_t magic = -1;
    std::int32_t menu = -1;
    std::int32_t level = -1;
    std::int32_t zenny = -1;
    std::vector<std::uint8_t> party;
    std::string inventory;
    std::string counters;
    std::string video_mode;
    std::uint32_t rng_seed = 0;
    bool has_rng_seed = false;

    [[nodiscard]] bool Active() const noexcept;
};

bool LoadSimSetupToml(const std::filesystem::path& path, SimSetup& out, std::string& error);

}
