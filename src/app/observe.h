#pragma once

#include "core/options.h"
#include "core/overlay_registry.h"

#include <span>

namespace bof3::observe {
inline constexpr int kReached = 0;
inline constexpr int kTimeout = 2;

void Start(const Options& options, std::span<const ProgramImage> images);

void OnFrame();

void OnImagesChanged(const OverlayRegistry& registry);

[[noreturn]] void Finish(int status, const char* reason);

void WriteReport(int status, const char* reason);

}
