#include "game/game.h"

#include "engine/cheats.h"
#include "engine/game.h"
#ifdef BOF3_WITH_SIM
#include "sim/bof3_sim_setup.h"
#endif

extern "C"
{
    void Bof3CheatSetNoEncounters(int enabled);
    void Bof3CheatRestorePartyHpAp(void);
    void Bof3CheatGrantMaxZenny(void);
    void Bof3CheatApplyMultipliers(int exp_mult, int zenny_mult, int drop_mult);
}

namespace
{
void SetNoEncountersBridge(bool enabled)
{
    Bof3CheatSetNoEncounters(enabled ? 1 : 0);
}

constexpr engine::GameCheats kBof3Cheats{
    .set_no_encounters = &SetNoEncountersBridge,
    .restore_party_hp_ap = &Bof3CheatRestorePartyHpAp,
    .grant_max_zenny = &Bof3CheatGrantMaxZenny,
    .apply_multipliers = &Bof3CheatApplyMultipliers,
};
}

int main(int argc, char** argv)
{
    engine::Game game = bof3::GameDescriptor();
#ifdef BOF3_WITH_SIM
    game.sim_setup = sim::Bof3SimSetup();
#endif
    game.cheats = &kBof3Cheats;
    return engine::Run(argc, argv, game);
}
