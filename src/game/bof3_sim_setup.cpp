#include "game/bof3_sim_setup.h"

#include "core/endian.h"
#include "engine/sim_setup.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace bof3
{
#ifdef NDEBUG

engine::ISimSetup* Bof3SimSetup()
{
    return nullptr;
}

#else

namespace
{
constexpr std::size_t kCharCount = 8U;
constexpr std::size_t kCharStride = 0xA4U;
constexpr std::size_t kSaveCharactersOffset = 0x090U;
constexpr std::size_t kCharLevelOffset = 0x06U;
constexpr std::size_t kCharPartyFlagsOffset = 0x07U;
constexpr std::size_t kCharExpOffset = 0x08U;
constexpr std::size_t kCharHpOffset = 0x14U;
constexpr std::size_t kCharApOffset = 0x16U;
constexpr std::size_t kCharStatsOffset = 0x1CU;
constexpr std::size_t kCharBaseStatsOffset = 0x3CU;
constexpr std::size_t kCharAbilitiesOffset = 0x5CU;
constexpr std::size_t kSaveZennyOffset = 0x678U;
constexpr std::size_t kSavePartyOrderOffset = 0x682U;
constexpr std::size_t kSaveLearnedAbilitiesOffset = 0x6A8U;
constexpr std::size_t kSavePlayClockOffset = 0x6E8U;
constexpr std::size_t kSaveBattleCountOffset = 0x754U;
constexpr std::size_t kSaveTotalZennyOffset = 0x758U;
constexpr std::size_t kSaveChestsOffset = 0x75CU;
constexpr std::size_t kSaveSearchSpotsOffset = 0x760U;
constexpr std::size_t kSaveFishingOffset = 0x764U;
constexpr std::size_t kSaveInventoryIdsOffset = 0x774U;
constexpr std::size_t kSaveInventoryCountsOffset = 0x974U;
constexpr std::size_t kSaveVitalItemsOffset = 0xB74U;
constexpr std::size_t kInvCategoryCount = 4U;
constexpr std::size_t kInvSlotsPerCategory = 0x80U;
constexpr std::size_t kVitalItemSlots = 0x20U;
constexpr std::size_t kPartySlotCount = 3U;
constexpr std::uint8_t kPartySlotEmpty = 0xFFU;
constexpr std::uint8_t kPartyFlagJoined = 0x01U;
constexpr std::uint8_t kMaxItemStack = 99U;
constexpr std::uint8_t kMaxClockHours = 99U;
constexpr std::uint8_t kMaxClockMinSec = 59U;
constexpr std::uint8_t kMaxClockTicks = 29U;
constexpr std::uint32_t kMaxZenny = 9999999U;
constexpr std::uint32_t kMaxCounter = 999999U;
constexpr std::uint32_t kMaxExp = 9999999U;
constexpr std::uint16_t kMinHp = 20U;
constexpr std::uint16_t kMaxHp = 999U;
constexpr std::uint16_t kMinAp = 5U;
constexpr std::uint16_t kMaxAp = 999U;
constexpr std::uint16_t kMinStat = 5U;
constexpr std::uint16_t kMaxStat = 255U;
constexpr std::int32_t kDefaultCoord = 0x00100000;
constexpr std::uint8_t kGameRequestAreaChange = 5U;
constexpr std::int32_t kVideoModeNtsc = 0;
constexpr std::int32_t kVideoModePal = 1;
constexpr std::uint32_t kLearnedAbilityWordBits = 32U;
constexpr std::size_t kLearnedAbilityWords = 8U;
constexpr std::size_t kStatPowerOffset = 4U;
constexpr std::size_t kStatDefenseOffset = 6U;
constexpr std::size_t kStatAgilityOffset = 8U;
constexpr std::size_t kStatIntelligenceOffset = 10U;
constexpr std::size_t kSampleItemModulo = 64U;
constexpr std::size_t kClockTicksOffset = 3U;
} // namespace

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    extern std::uint8_t g_SaveData[];
    extern std::uint8_t g_ScenarioState[];
    extern std::uint8_t g_GameRequest;
    void Game_RequestAreaChange(std::uint16_t area_id, std::int32_t x, std::int32_t y,
                                std::uint8_t facing);
    void Game_BattleStartEncounter(std::int32_t x, std::int32_t y, std::uint32_t group);
    void Game_BattleStartScripted(std::uint32_t encounter);
    long SetVideoMode(long mode);
}

// NOLINTEND(readability-identifier-naming)

namespace
{

void ApplyCharacterLevels(std::int32_t level)
{
    const auto clamped = static_cast<std::uint8_t>(std::clamp(level, 1, 99));
    const bool is_max = clamped >= 99U;
    const std::uint16_t hp = is_max ? kMaxHp : kMinHp;
    const std::uint16_t ap = is_max ? kMaxAp : kMinAp;
    const std::uint16_t stat = is_max ? kMaxStat : kMinStat;
    const std::uint32_t exp = is_max ? kMaxExp : 0U;

    for (std::size_t i = 0; i < kCharCount; ++i)
    {
        std::uint8_t* rec = g_SaveData + kSaveCharactersOffset + (i * kCharStride);
        rec[kCharLevelOffset] = clamped;
        core::WriteLe32(rec + kCharExpOffset, exp);
        core::WriteLe16(rec + kCharHpOffset, hp);
        core::WriteLe16(rec + kCharApOffset, ap);
        for (const std::size_t base : {kCharStatsOffset, kCharBaseStatsOffset})
        {
            core::WriteLe16(rec + base + 0U, hp);
            core::WriteLe16(rec + base + 2U, ap);
            core::WriteLe16(rec + base + kStatPowerOffset, stat);
            core::WriteLe16(rec + base + kStatDefenseOffset, stat);
            core::WriteLe16(rec + base + kStatAgilityOffset, stat);
            core::WriteLe16(rec + base + kStatIntelligenceOffset, stat);
        }
    }
}

void ApplyParty(const std::vector<std::uint8_t>& party)
{
    std::uint8_t* orders = g_SaveData + kSavePartyOrderOffset;
    for (std::size_t row = 0; row < 2U; ++row)
    {
        for (std::size_t slot = 0; slot < kPartySlotCount; ++slot)
        {
            const std::uint8_t id = slot < party.size() ? party[slot] : kPartySlotEmpty;
            orders[(row * kPartySlotCount) + slot] = id;
        }
    }
    for (const std::uint8_t id : party)
    {
        if (id < kCharCount)
        {
            std::uint8_t* rec = g_SaveData + kSaveCharactersOffset + (id * kCharStride);
            rec[kCharPartyFlagsOffset] |= kPartyFlagJoined;
        }
    }
}

void ApplyInventory(const std::string& mode)
{
    constexpr std::size_t kTotalSlots = kInvCategoryCount * kInvSlotsPerCategory;
    std::uint8_t* ids = g_SaveData + kSaveInventoryIdsOffset;
    std::uint8_t* counts = g_SaveData + kSaveInventoryCountsOffset;
    std::uint8_t* vitals = g_SaveData + kSaveVitalItemsOffset;
    if (mode == "empty")
    {
        std::memset(ids, 0, kTotalSlots);
        std::memset(counts, 0, kTotalSlots);
        std::memset(vitals, 0, kVitalItemSlots);
        return;
    }
    if (mode == "full")
    {
        for (std::size_t cat = 0; cat < kInvCategoryCount; ++cat)
        {
            for (std::size_t slot = 0; slot < kInvSlotsPerCategory; ++slot)
            {
                const std::size_t idx = (cat * kInvSlotsPerCategory) + slot;
                ids[idx] = static_cast<std::uint8_t>((slot % kSampleItemModulo) + 1U);
                counts[idx] = kMaxItemStack;
            }
        }
        for (std::size_t i = 0; i < kVitalItemSlots; ++i)
        {
            vitals[i] = static_cast<std::uint8_t>(i + 1U);
        }
    }
}

void ApplyCounters(const std::string& mode)
{
    if (mode != "max")
    {
        return;
    }
    g_SaveData[kSavePlayClockOffset + 0U] = kMaxClockHours;
    g_SaveData[kSavePlayClockOffset + 1U] = kMaxClockMinSec;
    g_SaveData[kSavePlayClockOffset + 2U] = kMaxClockMinSec;
    g_SaveData[kSavePlayClockOffset + kClockTicksOffset] = kMaxClockTicks;
    core::WriteLe32(g_SaveData + kSaveBattleCountOffset, kMaxCounter);
    core::WriteLe32(g_SaveData + kSaveTotalZennyOffset, kMaxZenny);
    core::WriteLe32(g_SaveData + kSaveChestsOffset, kMaxCounter);
    core::WriteLe32(g_SaveData + kSaveSearchSpotsOffset, kMaxCounter);
    core::WriteLe32(g_SaveData + kSaveFishingOffset, kMaxCounter);
}

void ApplyMagic(std::int32_t magic)
{
    const auto id = static_cast<std::uint32_t>(magic);
    const std::size_t word = id / kLearnedAbilityWordBits;
    const std::uint32_t bit = 1U << (id % kLearnedAbilityWordBits);
    if (word < kLearnedAbilityWords)
    {
        std::uint8_t* ptr =
            g_SaveData + kSaveLearnedAbilitiesOffset + (word * sizeof(std::uint32_t));
        core::WriteLe32(ptr, core::ReadLe32(ptr) | bit);
    }
    g_SaveData[kSaveCharactersOffset + kCharAbilitiesOffset] = static_cast<std::uint8_t>(id);
}

void ApplySaveMutations(const engine::SimSetup& setup)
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
        ApplyCharacterLevels(setup.level);
    }
    if (!setup.party.empty())
    {
        ApplyParty(setup.party);
    }
    if (!setup.inventory.empty())
    {
        ApplyInventory(setup.inventory);
    }
    if (setup.zenny >= 0)
    {
        const auto capped = static_cast<std::uint32_t>(
            std::clamp<std::int32_t>(setup.zenny, 0, static_cast<std::int32_t>(kMaxZenny)));
        core::WriteLe32(g_SaveData + kSaveZennyOffset, capped);
    }
    if (!setup.counters.empty())
    {
        ApplyCounters(setup.counters);
    }
    if (setup.magic >= 0)
    {
        ApplyMagic(setup.magic);
    }
}

void ApplyRequests(const engine::SimSetup& setup)
{
    if (setup.scenario >= 0)
    {
        g_ScenarioState[0] = static_cast<std::uint8_t>(setup.scenario);
        g_ScenarioState[1] = 0U;
        g_ScenarioState[2] = 0U;
    }
    if (setup.area >= 0)
    {
        const std::int32_t x = setup.area_x >= 0 ? setup.area_x : kDefaultCoord;
        const std::int32_t y = setup.area_y >= 0 ? setup.area_y : kDefaultCoord;
        Game_RequestAreaChange(static_cast<std::uint16_t>(setup.area), x, y,
                               static_cast<std::uint8_t>(setup.area_facing));
        g_GameRequest = kGameRequestAreaChange;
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
        g_GameRequest = static_cast<std::uint8_t>(setup.menu);
    }
}

class CBof3SimSetup final : public engine::ISimSetup
{
public:
    bool Apply(const engine::SimSetup& setup) override
    {
        ApplySaveMutations(setup);
        ApplyRequests(setup);
        return true;
    }
};

} // namespace

engine::ISimSetup* Bof3SimSetup()
{
    static CBof3SimSetup s_setup;
    return &s_setup;
}

#endif

} // namespace bof3
