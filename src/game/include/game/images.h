#pragma once

#include "core/overlay_registry.h"
#include "disc/disc_source.h"

#include <span>

namespace bof3::generated {
extern const std::span<const ProgramImage> kProgramImages;
extern const std::span<const LayoutFile> kDiscLayout;
extern const DiscIdentity kDiscIdentity;

}
