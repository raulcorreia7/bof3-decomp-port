#pragma once

#include "game/interface.h"

namespace bof3
{
class DiscSource;
class OverlayRegistry;

void ResolveDiscImages(OverlayRegistry& registry, DiscSource& disc);
bool InstallProgramLoader(OverlayRegistry& registry, const GameInterface& game);
void RebindEmiHandlers();

}
