#pragma once

#include "app/options.h"
#include "app/overlay_registry.h"
#include "game/images.h"

#include <span>

namespace bof3
{
inline constexpr int kObserveReached = 0;
inline constexpr int kObserveTimeout = 2;

void ObserveStart(const Options& options, std::span<const ProgramImage> images);

void ObserveOnFrame();

void ObserveImagesChanged(const OverlayRegistry& registry);

[[noreturn]] void ObserveFinish(int status, const char* reason);

void ObserveWriteReport(int status, const char* reason);

}
