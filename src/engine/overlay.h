#pragma once

#include "engine/disc_prompt.h"
#include "engine/game.h"
#include "engine/keybindings.h"
#include "engine/metrics.h"
#include "engine/options.h"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string_view>

namespace psx
{
class IDiscSource;
}

namespace engine
{
class IInput;
class Machine;
struct OverlayState;

enum class BootPhase : std::uint8_t
{
    Running = 0,
    Picker = 1,
    Fatal = 2,
};

struct OverlayConfig
{
    const Game* game = nullptr;
    Machine* machine = nullptr;
    psx::IDiscSource* disc = nullptr;
    Settings* settings = nullptr;
    MetricsTracker* metrics = nullptr;
    IInput* input = nullptr;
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

bool RunBootDiscPicker(const Game& game, std::string_view message, const DiscCheck& check);
void RunBootFatal(const Game& game, std::string_view sentence,
                  const std::filesystem::path& log_path);

}
