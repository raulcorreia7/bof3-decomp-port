#pragma once

namespace engine
{

struct Game;
struct Options;

[[nodiscard]] int RunDoctor(const Options& options, const Game& game);

} // namespace engine
