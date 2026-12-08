#pragma once

#include "engine/images.h"
#include "engine/options.h"
#include "engine/overlay_registry.h"

#include <span>

namespace engine
{
bool ArmDiffCapture(const Options& options, std::span<const ProgramImage> images,
                    const OverlayRegistry& registry);
}
