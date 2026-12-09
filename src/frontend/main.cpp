#include "game/game.h"
#include "game/save_codec.h"
#include "psx/audio.h"

#include "engine/cheats.h"
#include "engine/run.h"
#include "engine/save_cli.h"
#include "machine/game.h"
#ifdef BOF3_WITH_SIM
#include "sim/game_setup.h"
#endif

#include <cstddef>
#include <cstdint>

extern "C"
{
    void Bof3CheatSetNoEncounters(int enabled);
    void Bof3CheatRestorePartyHpAp(void);
    void Bof3CheatGrantMaxZenny(void);
    void Bof3CheatApplyMultipliers(int exp_mult, int zenny_mult, int drop_mult);
    void Bof3ApplyFastStory(int enabled);
    int Bof3ReadPartyPos(std::int32_t* x, std::int32_t* y);
    // NOLINTBEGIN(readability-identifier-naming)
    std::size_t Psx_SndSnapshotSize(void);
    int Psx_SndCaptureSnapshot(void* dst, std::size_t size);
    int Psx_SndRestoreSnapshot(const void* src, std::size_t size);
    // NOLINTEND(readability-identifier-naming)
}

namespace
{
void SetNoEncountersBridge(bool enabled)
{
    Bof3CheatSetNoEncounters(enabled ? 1 : 0);
}

void ApplyFastStoryBridge(bool enabled)
{
    Bof3ApplyFastStory(enabled ? 1 : 0);
}

bool ReadPartyPosBridge(std::int32_t& x, std::int32_t& y)
{
    return Bof3ReadPartyPos(&x, &y) != 0;
}

constexpr engine::GameCheats kBof3Cheats{
    .set_no_encounters = &SetNoEncountersBridge,
    .restore_party_hp_ap = &Bof3CheatRestorePartyHpAp,
    .grant_max_zenny = &Bof3CheatGrantMaxZenny,
    .apply_multipliers = &Bof3CheatApplyMultipliers,
    .apply_fast_story = &ApplyFastStoryBridge,
    .read_party_pos = &ReadPartyPosBridge,
};
} // namespace

int main(int argc, char** argv)
{
    psx::SetSndSnapshotHooks(&Psx_SndSnapshotSize, &Psx_SndCaptureSnapshot,
                             &Psx_SndRestoreSnapshot);
    engine::Game game = bof3::GameDescriptor();
    game.save_codec = &bof3::Bof3SaveSlotCodec();
    engine::SetSaveSlotCodec(game.save_codec);
#ifdef BOF3_WITH_SIM
    game.sim_setup = sim::Bof3SimSetup();
#endif
    game.cheats = &kBof3Cheats;
    return engine::Run(argc, argv, game);
}
