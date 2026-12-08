#pragma once

#include "engine/game.h"
#include "engine/keybindings.h"
#include "engine/metrics.h"
#include "engine/options.h"

#include <filesystem>
#include <memory>

namespace psx
{
class IDiscSource;
}

namespace engine
{
class InputManager;
class Machine;
class WindowController;
struct OverlayState;

struct OverlayConfig
{
    const Game* game = nullptr;
    Machine* machine = nullptr;
    psx::IDiscSource* disc = nullptr;
    Settings* settings = nullptr;
    MetricsTracker* metrics = nullptr;
    InputManager* input = nullptr;
    WindowController* window = nullptr;
    std::filesystem::path settings_file;
    std::filesystem::path save_dir;
    std::filesystem::path data_dir;
    bool force_fast_cd_load = false;
};

class OverlayController
{
public:
    OverlayController();
    ~OverlayController();

    OverlayController(const OverlayController&) = delete;
    OverlayController& operator=(const OverlayController&) = delete;

    void Install(const OverlayConfig& config);
    void Close();

    [[nodiscard]] bool IsPaused() const;
    [[nodiscard]] unsigned FastForwardSteps() const;
    [[nodiscard]] bool IsUncappedFastForward() const;

    void StepPaused();
    void AfterVBlank(const RouterOutput& router, bool presented, const FrameSample& sample);

private:
    std::unique_ptr<OverlayState> m_state;
};

void ApplyRuntimeSettings(const Settings& settings);

} // namespace engine
