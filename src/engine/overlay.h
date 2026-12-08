#pragma once

#include "engine/game.h"
#include "engine/keybindings.h"
#include "engine/options.h"

#include <filesystem>

namespace psx
{
class DiscSource;
}

namespace engine
{
class Machine;

struct OverlayConfig
{
    const Game* game = nullptr;
    Machine* machine = nullptr;
    psx::DiscSource* disc = nullptr;
    Settings* settings = nullptr;
    std::filesystem::path settings_file;
    std::filesystem::path save_dir;
};

void InstallOverlay(const OverlayConfig& config);

void CloseOverlay();

[[nodiscard]] bool OverlayIsPaused();

[[nodiscard]] unsigned OverlayFastForwardSteps();

[[nodiscard]] bool OverlayIsUncappedFastForward();

void StepOverlayPaused();

void OverlayAfterVBlank(const RouterOutput& router, bool presented, float frame_ms, float sim_ms,
                        float gpu_ms, float present_ms, float sim_rate);

void ApplyRuntimeSettings(const Settings& settings);

}
