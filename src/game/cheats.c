#include "battle/records.h"
#include "game/state.h"
#include "menu/gameui.h"
#include "menu/panel.h"
#include "menu/save_data.h"
#include "slus/data.h"

extern void UI_MessageRunScript(void);

#ifdef BOF3_HAS_OVERLAYS
extern u8 g_BattleDropChances[8];
#endif

enum
{
    kFastStoryMaxScriptSteps = 256,
    kMessagePanelDrawState = 2,
    kMessageStateRun = 0,
    kMessageStateTick = 1,
    kMessageStateEnd = 2,
    kMessageStatePage = 3,
    kMessageStateBoxEnd = 7,
    kMessagePageLastPhase = 6
};

static u32 s_last_battle_exp = 0;
static s32 s_last_battle_zenny = 0;
static int s_tracking_battle = 0;
static int s_instant_message_active = 0;
static const u8 s_drop_baseline[8] = {0x00, 0x00, 0x01, 0x03, 0x07, 0x1F, 0x7F, 0xFF};

void Bof3CheatSetNoEncounters(int enabled)
{
    if (enabled)
    {
        g_EncounterSteps = 0;
    }
}

void Bof3CheatsReset(void)
{
    s_last_battle_exp = 0;
    s_last_battle_zenny = 0;
    s_tracking_battle = 0;
    s_instant_message_active = 0;
}

void Bof3CheatRestorePartyHpAp(void)
{
    int i;
    for (i = 0; i < CHAR_INDEX_COUNT; ++i)
    {
        if (g_SaveData.characters[i].stats.max_hp > 0)
        {
            g_SaveData.characters[i].hp = g_SaveData.characters[i].stats.max_hp;
            g_SaveData.characters[i].ap = g_SaveData.characters[i].stats.max_ap;
        }
    }
    for (i = 0; i < 3; ++i)
    {
        if (g_Game.members[i].chr.stats.max_hp > 0)
        {
            g_Game.members[i].chr.hp = g_Game.members[i].chr.stats.max_hp;
            g_Game.members[i].chr.ap = g_Game.members[i].chr.stats.max_ap;
        }
    }
}

void Bof3CheatGrantMaxZenny(void)
{
    g_SaveData.zenny = 9999999U;
}

void Bof3CheatApplyMultipliers(int exp_mult, int zenny_mult, int drop_mult)
{
    if (g_Battle.phase.mode > 0 && g_Battle.phase.mode < BATTLE_MODE_RESULT)
    {
        if (!s_tracking_battle)
        {
            s_tracking_battle = 1;
            s_last_battle_exp = g_Battle.outcome.reward_exp;
            s_last_battle_zenny = g_Battle.outcome.reward_zenny;
        }
        else
        {
            if (exp_mult > 1 && g_Battle.outcome.reward_exp > s_last_battle_exp)
            {
                u32 delta = g_Battle.outcome.reward_exp - s_last_battle_exp;
                g_Battle.outcome.reward_exp += delta * (u32)(exp_mult - 1);
            }
            if (zenny_mult > 1 && g_Battle.outcome.reward_zenny > s_last_battle_zenny)
            {
                s32 delta = g_Battle.outcome.reward_zenny - s_last_battle_zenny;
                g_Battle.outcome.reward_zenny += delta * (zenny_mult - 1);
            }
            s_last_battle_exp = g_Battle.outcome.reward_exp;
            s_last_battle_zenny = g_Battle.outcome.reward_zenny;
        }
    }
    else
    {
        s_tracking_battle = 0;
        s_last_battle_exp = 0;
        s_last_battle_zenny = 0;
    }

#ifdef BOF3_HAS_OVERLAYS
    {
        int i;
        for (i = 1; i < 8; ++i)
        {
            if (drop_mult <= 1)
            {
                g_BattleDropChances[i] = s_drop_baseline[i];
            }
            else
            {
                int scaled = (int)s_drop_baseline[i] * drop_mult;
                g_BattleDropChances[i] = scaled > 255 ? 255 : (u8)scaled;
            }
        }
    }
#else
    (void)drop_mult;
#endif
}

static void StepMessageReveal(int steps, int instant)
{
    int step;
    if (g_UIPanelTasks[0].state != kMessagePanelDrawState || g_UIMessageState.cursor == 0)
    {
        return;
    }
    for (step = 0; step < steps; ++step)
    {
        if (g_UIMessageState.state == kMessageStateRun)
        {
            UI_MessageRunScript();
        }
        else if (g_UIMessageState.state == kMessageStateTick)
        {
            if (instant || --g_UIMessageState.count == 0)
            {
                g_UIMessageState.count = 0;
                g_UIMessageState.state = kMessageStateRun;
                if (instant)
                {
                    UI_MessageRunScript();
                }
            }
        }
        else
        {
            return;
        }
    }
}

void Bof3ApplyMessageSpeed(int multiplier)
{
    const int instant = multiplier == 0;
    int panel_open;
    if (!instant && s_instant_message_active)
    {
        g_UIMessageState.flags &= (u16)~FRONTEND_FLAG_ADVANCE_REQUEST;
    }
    s_instant_message_active = instant;
    if (multiplier == 1)
    {
        return;
    }
    panel_open = g_UIPanelTasks[0].active != 0 && g_UIPanelTasks[0].panel == 0 &&
                 g_UIPanelTasks[0].mode == 0;
    if (!panel_open)
    {
        if (instant)
        {
            g_UIMessageState.flags &= (u16)~FRONTEND_FLAG_ADVANCE_REQUEST;
        }
        return;
    }
    StepMessageReveal(instant ? kFastStoryMaxScriptSteps : multiplier - 1, instant);
    if (!instant)
    {
        return;
    }
    if ((g_UIMessageState.state == kMessageStateEnd ||
         g_UIMessageState.state == kMessageStatePage) &&
        g_UIMessageState.step == 0)
    {
        g_UIMessageState.flags |= FRONTEND_FLAG_ADVANCE_REQUEST;
    }
    else
    {
        g_UIMessageState.flags &= (u16)~FRONTEND_FLAG_ADVANCE_REQUEST;
    }
    if (g_UIMessageState.state == kMessageStatePage && g_UIMessageState.step == 1)
    {
        g_UIMessageState.count = 0;
        if (g_UIMessageState.phase < kMessagePageLastPhase)
        {
            g_UIMessageState.phase = kMessagePageLastPhase;
        }
    }
    else if (g_UIMessageState.state == kMessageStateBoxEnd && g_UIMessageState.step == 0)
    {
        g_UIMessageState.count = 0;
    }
}

int Bof3ReadPartyPos(s32* x, s32* y)
{
    if (x == 0 || y == 0)
    {
        return 0;
    }
    *x = g_PartyPos.x.fixed;
    *y = g_PartyPos.y.fixed;
    return 1;
}
