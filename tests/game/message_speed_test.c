#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wconversion"
#endif
#include "game/state.h"

#include "battle/records.h"
#include "menu/gameui.h"
#include "menu/panel.h"
#include "menu/save_data.h"
#include "slus/data.h"
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#endif

#include <stdio.h>

void Bof3ApplyMessageSpeed(int multiplier);

BattleState g_Battle;
u8 g_BattleDropChances[8];
s16 g_EncounterSteps;
GameState g_Game;
SaveData g_SaveData;
ScrollActor g_ScrollActor;
MessageState g_UIMessageState;
MenuPanelTask g_UIPanelTasks[MENU_PANEL_COUNT];

enum
{
    kRun = 0,
    kTick = 1,
    kPage = 3,
    kChoiceTimer = 4,
    kChoice = 5,
    kDraw = 2
};

static int s_script_calls;
static u8 s_next_state;
static u8 s_script;

void UI_MessageRunScript(void)
{
    ++s_script_calls;
    g_UIMessageState.state = s_next_state;
}

#define CHECK(expr)                                                                                \
    do                                                                                             \
    {                                                                                              \
        if (!(expr))                                                                               \
        {                                                                                          \
            fprintf(stderr, "line %d: %s\n", __LINE__, #expr);                                     \
            return 1;                                                                              \
        }                                                                                          \
    } while (0)

int main(void)
{
    g_SaveData.message_speed = 2;
    g_UIPanelTasks[0].active = 1;
    g_UIPanelTasks[0].state = kDraw;
    g_UIMessageState.cursor = &s_script;
    g_UIMessageState.state = kTick;
    g_UIMessageState.count = 6;
    Bof3ApplyMessageSpeed(1);
    CHECK(g_UIMessageState.count == 6);
    Bof3ApplyMessageSpeed(2);
    CHECK(g_UIMessageState.count == 5);
    Bof3ApplyMessageSpeed(4);
    CHECK(g_UIMessageState.count == 2);

    g_UIMessageState.state = kRun;
    s_next_state = kPage;
    Bof3ApplyMessageSpeed(4);
    CHECK(s_script_calls == 1 && g_UIMessageState.state == kPage);
    CHECK((g_UIMessageState.flags & FRONTEND_FLAG_ADVANCE_REQUEST) == 0);
    Bof3ApplyMessageSpeed(0);
    CHECK((g_UIMessageState.flags & FRONTEND_FLAG_ADVANCE_REQUEST) != 0);

    g_UIMessageState.state = kRun;
    s_next_state = kChoiceTimer;
    g_UIMessageState.count = 9;
    Bof3ApplyMessageSpeed(0);
    CHECK(s_script_calls == 2 && g_UIMessageState.state == kChoiceTimer);
    CHECK((g_UIMessageState.flags & FRONTEND_FLAG_ADVANCE_REQUEST) == 0);
    CHECK(g_UIMessageState.count == 9);
    g_UIMessageState.state = kChoice;
    Bof3ApplyMessageSpeed(4);
    Bof3ApplyMessageSpeed(0);
    CHECK(s_script_calls == 2 && g_UIMessageState.state == kChoice);

    g_UIPanelTasks[0].mode = 1;
    g_UIMessageState.state = kRun;
    Bof3ApplyMessageSpeed(0);
    CHECK(s_script_calls == 2 && g_SaveData.message_speed == 2);
    return 0;
}
