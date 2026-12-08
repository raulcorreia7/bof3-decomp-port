#pragma once

#include "app/keybindings.h"
#include "app/options.h"

#include <filesystem>

namespace bof3
{
class DiscSource;
class Machine;

struct OverlayConfig
{
    Machine* machine = nullptr;
    DiscSource* disc = nullptr;
    Settings* settings = nullptr;
    std::filesystem::path settings_file;
    std::filesystem::path save_dir;
    bool internal_res_locked = false;
};

void InstallOverlay(const OverlayConfig& config);

void CloseOverlay();

[[nodiscard]] bool OverlayIsPaused();

[[nodiscard]] unsigned OverlayFastForwardSteps();

void StepOverlayPaused();

void OverlayAfterVBlank(const RouterOutput& router, bool presented, float frame_ms, float sim_ms,
                        float gpu_ms, float present_ms, float sim_rate);

void ApplyRuntimeSettings(const Settings& settings, bool internal_res_locked);

}
