#pragma once

#include <cstdint>

namespace bof3
{

void ResetVSyncState();

[[nodiscard]] std::uint64_t VSyncCount();

[[nodiscard]] int PendingVBlanks();

void ConsumeOneVBlank();

[[nodiscard]] int SyntheticHBlank();

void RefreshPadBuffers();

void RunKernelVBlank();

}
