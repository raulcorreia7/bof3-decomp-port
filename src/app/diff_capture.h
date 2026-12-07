#pragma once

#include "app/options.h"
#include "app/overlay_registry.h"
#include "game/images.h"

#include <span>

namespace bof3
{
bool ArmDiffCapture(const Options& options, std::span<const ProgramImage> images,
                    const OverlayRegistry& registry);
}
