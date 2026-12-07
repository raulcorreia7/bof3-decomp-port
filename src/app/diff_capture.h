#pragma once

#include "core/options.h"
#include "core/overlay_registry.h"

#include <span>

namespace bof3 {
bool ArmDiffCapture(const Options& options, std::span<const ProgramImage> images,
                    const OverlayRegistry& registry);

}
