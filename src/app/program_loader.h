#pragma once

namespace bof3 {
class DiscSource;
class OverlayRegistry;

void ResolveDiscImages(OverlayRegistry& registry, DiscSource& disc);
bool InstallProgramLoader(OverlayRegistry& registry);

}
