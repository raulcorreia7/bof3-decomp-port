#pragma once

namespace machine
{
struct Game;
}

namespace engine
{

struct Options;

[[nodiscard]] int RunDoctor(const Options& options, const machine::Game& game);

}
