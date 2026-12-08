#include "game/bof3_game.h"
#include "game/bof3_sim_setup.h"

#include "engine/game.h"

int main(int argc, char** argv)
{
    engine::Game game = bof3::GameDescriptor();
    game.sim_setup = bof3::Bof3SimSetup();
    return engine::Run(argc, argv, game);
}
