#include "sim/game_setup.h"

#include "core/math.h"
#include "machine/game.h"
#include "sim/setup.h"

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <string>

namespace sim
{
#ifdef NDEBUG

machine::ISimSetup* Bof3SimSetup()
{
    return nullptr;
}

#else

namespace
{
constexpr std::uint32_t kMaxZenny = 9999999U;
constexpr std::int32_t kDefaultCoord = 0x00100000;
constexpr std::uint8_t kGameRequestAreaChange = 5U;
constexpr std::int32_t kVideoModeNtsc = 0;
constexpr std::int32_t kVideoModePal = 1;
}

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    void Game_RequestAreaChange(std::uint16_t area_id, std::int32_t x, std::int32_t y,
                                std::uint8_t facing);
    void Game_BattleStartEncounter(std::int32_t x, std::int32_t y, std::uint32_t group);
    void Game_BattleStartScripted(std::uint32_t encounter);
    long SetVideoMode(long mode);
    void Bof3SimApplyCharacterLevels(int level);
    void Bof3SimApplyParty(const std::uint8_t* party, std::size_t count);
    void Bof3SimClearInventory();
    void Bof3SimFillInventory();
    void Bof3SimSetZenny(std::uint32_t zenny);
    void Bof3SimApplyMaxCounters();
    void Bof3SimApplyMagic(int magic);
    void Bof3SimSetScenario(int scenario);
    void Bof3SimSetGameRequest(std::uint8_t request);
}

// NOLINTEND(readability-identifier-naming)

namespace
{

void ApplyInventory(const std::string& mode)
{
    if (mode == "empty")
    {
        Bof3SimClearInventory();
        return;
    }
    if (mode == "full")
    {
        Bof3SimFillInventory();
    }
}

void ApplySaveMutations(const SimSetup& setup)
{
    if (setup.video_mode == "pal")
    {
        (void)SetVideoMode(kVideoModePal);
    }
    else if (setup.video_mode == "ntsc")
    {
        (void)SetVideoMode(kVideoModeNtsc);
    }
    if (setup.has_rng_seed)
    {
        std::srand(setup.rng_seed);
    }
    if (setup.level >= 0)
    {
        Bof3SimApplyCharacterLevels(setup.level);
    }
    if (!setup.party.empty())
    {
        Bof3SimApplyParty(setup.party.data(), setup.party.size());
    }
    if (!setup.inventory.empty())
    {
        ApplyInventory(setup.inventory);
    }
    if (setup.zenny >= 0)
    {
        const auto capped = static_cast<std::uint32_t>(
            core::Clamp<std::int32_t>(setup.zenny, 0, static_cast<std::int32_t>(kMaxZenny)));
        Bof3SimSetZenny(capped);
    }
    if (setup.counters == "max")
    {
        Bof3SimApplyMaxCounters();
    }
    if (setup.magic >= 0)
    {
        Bof3SimApplyMagic(setup.magic);
    }
}

void ApplyRequests(const SimSetup& setup)
{
    if (setup.scenario >= 0)
    {
        Bof3SimSetScenario(setup.scenario);
    }
    if (setup.area >= 0)
    {
        const std::int32_t x = setup.area_x >= 0 ? setup.area_x : kDefaultCoord;
        const std::int32_t y = setup.area_y >= 0 ? setup.area_y : kDefaultCoord;
        Game_RequestAreaChange(static_cast<std::uint16_t>(setup.area), x, y,
                               static_cast<std::uint8_t>(setup.area_facing));
        Bof3SimSetGameRequest(kGameRequestAreaChange);
    }
    if (setup.battle_group >= 0)
    {
        Game_BattleStartEncounter(kDefaultCoord, kDefaultCoord,
                                  static_cast<std::uint32_t>(setup.battle_group));
        if (setup.battle_group > 0)
        {
            Game_BattleStartScripted(static_cast<std::uint32_t>(setup.battle_group));
        }
    }
    if (setup.menu >= 0)
    {
        Bof3SimSetGameRequest(static_cast<std::uint8_t>(setup.menu));
    }
}

class CBof3SimSetup final : public machine::ISimSetup
{
public:
    bool Load(const std::filesystem::path& path, std::string& error) override
    {
        return LoadSimSetupToml(path, m_setup, error);
    }

    [[nodiscard]] bool Active() const noexcept override { return m_setup.Active(); }

    bool Apply() override
    {
        ApplySaveMutations(m_setup);
        ApplyRequests(m_setup);
        return true;
    }

private:
    SimSetup m_setup;
};

}

machine::ISimSetup* Bof3SimSetup()
{
    static CBof3SimSetup s_setup;
    return &s_setup;
}

#endif

}
