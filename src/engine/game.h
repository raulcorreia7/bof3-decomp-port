#pragma once

#include "engine/images.h"

#include <cstdint>
#include <span>
#include <string_view>

namespace psx
{
class IDiscSource;
}

namespace engine
{
struct GameCheats;
class ISimSetup;
class OverlayRegistry;

struct Game
{
    std::string_view title{};
    std::string_view short_name{};
    std::string_view serial{};
    std::string_view region{};
    std::string_view boot_exe{};
    std::string_view config_name{};
    bool is_pal = false;
    std::string_view logo_movie_path{};
    std::uint32_t logo_movie_sectors = 0;

    std::span<const ProgramImage> overlays{};
    std::span<const StateRegion> resident_state{};
    bool (*on_boot)(psx::IDiscSource& disc, OverlayRegistry& overlays) = nullptr;
    void (*main)() = nullptr;
    ISimSetup* sim_setup = nullptr;
    const GameCheats* cheats = nullptr;
};

int Run(int argc, char** argv, const Game& game);

} // namespace engine
