#pragma once

#include "engine/images.h"
#include "engine/options.h"
#include "engine/overlay_registry.h"

#include <span>

namespace engine
{
inline constexpr int kObserveReached = 0;
inline constexpr int kObserveTimeout = 2;

void ObserveStart(const Options& options, std::span<const ProgramImage> images);

void ObserveOnFrame();

void ObserveImagesChanged(const OverlayRegistry& registry);

[[noreturn]] void ObserveFinish(int status, const char* reason);

void ObserveWriteReport(int status, const char* reason);

}
