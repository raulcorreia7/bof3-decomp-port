#pragma once

#include "engine/keybindings.h"
#include "engine/metrics.h"
#include "engine/options.h"
#include "machine/game.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace psx
{
class AudioOut;
class IDiscSource;
}

namespace engine
{
using psx::AudioOut;
class CCheats;
class COverlayBridge;
class CRewindFeature;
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
    CCheats* cheats = nullptr;
    CRewindFeature* rewind = nullptr;
    MetricsTracker* metrics = nullptr;
    IInput* input = nullptr;
    AudioOut* audio = nullptr;
    std::function<Machine*()> reset_machine;
    std::function<void()> on_settings_changed;
    std::filesystem::path settings_file;
    std::filesystem::path save_dir;
    std::filesystem::path data_dir;
    bool force_fast_cd_load = false;
    bool offscreen = false;
    bool vanilla = false;
    std::string initial_surface;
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
    void PollFastForward(const RouterOutput& router);
    void AfterVBlank(const RouterOutput& router, bool presented, const FrameSample& sample);

    [[nodiscard]] OverlayState& State() noexcept { return *m_state; }

    [[nodiscard]] const OverlayState& State() const noexcept { return *m_state; }

private:
    std::unique_ptr<OverlayState> m_state;
    std::unique_ptr<COverlayBridge> m_bridge;
};

void ApplyRuntimeSettings(const Settings& settings, AudioOut* audio = nullptr);

using DiscCheck = std::function<std::string(const std::filesystem::path&)>;

std::string WrongDiscSentence(const std::optional<std::string>& found, const Game& game,
                              std::string_view reason);
std::filesystem::path ExecutableDir();
[[nodiscard]] bool IsPortableMode();
std::filesystem::path SettingsDir(std::string_view config_name);
bool AskForDisc(const Game& game, std::string_view message, const DiscCheck& check,
                const std::filesystem::path& settings_file = {}, Settings* settings = nullptr);
void ShowFatal(const Game& game, std::string_view sentence);

bool RunBootDiscPicker(const Game& game, std::string_view message, const DiscCheck& check);
void RunBootFatal(const Game& game, std::string_view sentence,
                  const std::filesystem::path& log_path);

}
