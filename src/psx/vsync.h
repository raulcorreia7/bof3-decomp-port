#pragma once

#include <cstdint>
#include <span>
#include <vector>

namespace bof3
{

void ResetVSyncState();

[[nodiscard]] std::uint64_t VSyncCount();

[[nodiscard]] int PendingVBlanks();

[[nodiscard]] int LastYieldMode();

void ConsumeOneVBlank();

[[nodiscard]] int SyntheticHBlank();

void RefreshPadBuffers();

void RunKernelVBlank();

[[nodiscard]] std::vector<std::uint8_t> CaptureVSyncSnapshot();

[[nodiscard]] bool RestoreVSyncSnapshot(std::span<const std::uint8_t> data);

}
