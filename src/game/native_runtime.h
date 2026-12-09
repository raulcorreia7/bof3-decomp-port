#pragma once

#include "machine/images.h"
#include "machine/overlay_registry.h"

#include <cstdint>
#include <span>

namespace bof3
{

[[nodiscard]] std::span<const engine::ProgramImage> NativeProgramImages();
[[nodiscard]] std::span<const engine::StateRegion> NativeStateRegions();
[[nodiscard]] std::span<const engine::StatePointerSpan> NativePointerSpans();
[[nodiscard]] engine::OverlayRegistry::SlotHooks NativeSlotHooks();
[[nodiscard]] std::uint32_t* NativeEmiStepPtr();
void NativeResetAll();

} // namespace bof3
