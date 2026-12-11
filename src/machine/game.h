#pragma once

#include "machine/images.h"

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>

namespace psx
{
class IDiscSource;
}

namespace machine
{
class ISaveSlotCodec;
class IUiSkinProvider;
class OverlayRegistry;

struct GameCheats
{
    void (*set_no_encounters)(bool enabled) = nullptr;
    void (*restore_party_hp_ap)() = nullptr;
    void (*grant_max_zenny)() = nullptr;
    void (*apply_multipliers)(int exp_mult, int zenny_mult, int drop_mult) = nullptr;
    void (*apply_message_speed)(int multiplier) = nullptr;
    bool (*read_party_pos)(std::int32_t& x, std::int32_t& y) = nullptr;
    void (*reset)() = nullptr;
};

class ISimSetup
{
public:
    ISimSetup() = default;
    virtual ~ISimSetup() = default;

    ISimSetup(const ISimSetup&) = delete;
    ISimSetup& operator=(const ISimSetup&) = delete;
    ISimSetup(ISimSetup&&) = delete;
    ISimSetup& operator=(ISimSetup&&) = delete;

    virtual bool Load(const std::filesystem::path& path, std::string& error) = 0;
    [[nodiscard]] virtual bool Active() const noexcept = 0;
    virtual bool Apply() = 0;
};

struct Game
{
    std::string_view title{};
    std::string_view short_name{};
    std::string_view serial{};
    std::string_view region{};
    std::string_view boot_exe{};
    std::string_view config_name{};
    bool is_pal = false;
    std::string_view logo_exe_path{};
    std::string_view logo_movie_path{};
    std::uint32_t logo_movie_sectors = 0;
    std::string_view battle_image_prefix{};
    std::string_view boss_image_prefix{};
    std::string_view area_image_prefix{};

    std::span<const ProgramImage> overlays{};
    std::span<const StateRegion> resident_state{};
    std::span<const StatePointerSpan> resident_pointers{};
    bool (*on_boot)(psx::IDiscSource& disc, OverlayRegistry& overlays) = nullptr;
    void (*main)() = nullptr;
    ISimSetup* sim_setup = nullptr;
    const GameCheats* cheats = nullptr;
    const ISaveSlotCodec* save_codec = nullptr;
    const IUiSkinProvider* ui_skin = nullptr;
};

} // namespace machine
