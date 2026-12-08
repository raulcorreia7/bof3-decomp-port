#include "game/usa_game.h"

#include "engine/game.h"

int main(int argc, char** argv)
{
    return engine::Run(argc, argv, bof3::UsaGame());
}
