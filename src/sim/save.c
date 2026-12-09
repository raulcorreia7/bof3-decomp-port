#include "menu/save_data.h"
#include "scenario/state.h"
#include "sys/sched.h"

#include <string.h>

enum
{
    kInvCategoryCount = 4,
    kPartySlotEmpty = 0xFF,
    kMaxItemStack = 99,
    kMaxClockHours = 99,
    kMaxClockMinSec = 59,
    kMaxClockTicks = 29,
    kMaxZenny = 9999999,
    kMaxCounter = 999999,
    kMaxExp = 9999999,
    kMinHp = 20,
    kMaxHp = 999,
    kMinAp = 5,
    kMaxAp = 999,
    kMinStat = 5,
    kMaxStat = 255,
    kLearnedAbilityWordBits = 32,
    kLearnedAbilityWords = 8,
    kSampleItemModulo = 64
};

void Bof3SimApplyCharacterLevels(int level)
{
    u8 clamped;
    int is_max;
    u16 hp;
    u16 ap;
    u16 stat;
    u32 exp;
    int i;

    if (level < 1)
    {
        clamped = 1;
    }
    else if (level > 99)
    {
        clamped = 99;
    }
    else
    {
        clamped = (u8)level;
    }

    is_max = clamped >= 99;
    hp = is_max ? kMaxHp : kMinHp;
    ap = is_max ? kMaxAp : kMinAp;
    stat = is_max ? kMaxStat : kMinStat;
    exp = is_max ? (u32)kMaxExp : 0U;

    for (i = 0; i < CHAR_INDEX_COUNT; ++i)
    {
        Character* rec = &g_SaveData.characters[i];
        rec->level = clamped;
        rec->exp = exp;
        rec->hp = hp;
        rec->ap = ap;
        rec->stats.max_hp = hp;
        rec->stats.max_ap = ap;
        rec->stats.power = stat;
        rec->stats.defense = stat;
        rec->stats.agility = stat;
        rec->stats.intelligence = stat;
        rec->base.max_hp = hp;
        rec->base.max_ap = ap;
        rec->base.power = stat;
        rec->base.defense = stat;
        rec->base.agility = stat;
        rec->base.intelligence = stat;
    }
}

void Bof3SimApplyParty(const u8* party, size_t count)
{
    int row;
    size_t slot;
    size_t i;

    for (row = 0; row < PARTY_ORDER_COUNT; ++row)
    {
        for (slot = 0; slot < PARTY_SLOT_COUNT; ++slot)
        {
            g_SaveData.party.order[row][slot] = slot < count ? party[slot] : (u8)kPartySlotEmpty;
        }
    }
    for (i = 0; i < count; ++i)
    {
        if (party[i] < CHAR_INDEX_COUNT)
        {
            g_SaveData.characters[party[i]].party_flags |= PARTY_FLAG_JOINED;
        }
    }
}

void Bof3SimClearInventory(void)
{
    memset(g_SaveData.inventory_ids, 0, sizeof(g_SaveData.inventory_ids));
    memset(g_SaveData.inventory_counts, 0, sizeof(g_SaveData.inventory_counts));
    memset(g_SaveData.vital_item_ids, 0, sizeof(g_SaveData.vital_item_ids));
}

void Bof3SimFillInventory(void)
{
    int cat;
    int slot;
    int i;

    for (cat = 0; cat < kInvCategoryCount; ++cat)
    {
        for (slot = 0; slot < INV_SLOTS_PER_CATEGORY; ++slot)
        {
            g_SaveData.inventory_ids[cat][slot] = (u8)((slot % kSampleItemModulo) + 1);
            g_SaveData.inventory_counts[cat][slot] = kMaxItemStack;
        }
    }
    for (i = 0; i < INV_VITAL_ITEM_SLOTS; ++i)
    {
        g_SaveData.vital_item_ids[i] = (u8)(i + 1);
    }
}

void Bof3SimSetZenny(u32 zenny)
{
    g_SaveData.zenny = zenny > (u32)kMaxZenny ? (u32)kMaxZenny : zenny;
}

void Bof3SimApplyMaxCounters(void)
{
    g_SaveData.play_clock.hours = kMaxClockHours;
    g_SaveData.play_clock.minutes = kMaxClockMinSec;
    g_SaveData.play_clock.seconds = kMaxClockMinSec;
    g_SaveData.play_clock.thirtieths = kMaxClockTicks;
    g_SaveData.battle_count = kMaxCounter;
    g_SaveData.total_zenny_earned = kMaxZenny;
    g_SaveData.chests_opened = kMaxCounter;
    g_SaveData.search_spots_found = kMaxCounter;
    g_SaveData.fishing_sessions = kMaxCounter;
}

void Bof3SimApplyMagic(int magic)
{
    u32 id = (u32)magic;
    u32 word = id / (u32)kLearnedAbilityWordBits;
    u32 bit = 1U << (id % (u32)kLearnedAbilityWordBits);

    if (word < (u32)kLearnedAbilityWords)
    {
        g_SaveData.learned_abilities[word] |= bit;
    }
    g_SaveData.characters[0].abilities.healing[0] = (u8)id;
}

void Bof3SimSetScenario(int scenario)
{
    g_ScenarioState.scenario_id = (s8)scenario;
    g_ScenarioState.flags_01 = 0U;
    g_ScenarioState.mode = 0U;
}

void Bof3SimSetGameRequest(u8 request)
{
    g_GameRequest = request;
}
