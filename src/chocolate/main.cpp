#include "game/game.h"
#include "psx/disc.h"
#include "psx/memcard.h"

#include "chocolate/config.h"
#include "core/clock.h"
#include "core/log.h"
#include "core/raii.h"
#include "frontend/audio_out.h"
#include "frontend/digest_log.h"
#include "frontend/host.h"
#include "frontend/pad_input.h"
#include "frontend/video_sdl3.h"
#include "machine/game.h"
#include "machine/machine.h"
#include "platform/platform.h"
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_hints.h>
#include <SDL3/SDL_keycode.h>
#include <SDL3/SDL_stdinc.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <format>
#include <optional>
#include <string>
#include <system_error>
#include <vector>

namespace chocolate
{
namespace
{

constexpr int kUsageExitCode = 2;

void SetAspect(bool integer_scale)
{
    psx::SetAspectMode(
        static_cast<int>(integer_scale ? psx::AspectMode::Integer : psx::AspectMode::FourThree));
}

class WindowInput final : public psx::IEventListener
{
public:
    explicit WindowInput(bool integer_scale) : m_integer_scale(integer_scale)
    {
        (void)m_pads.OpenConnected();
        psx::SetHostEventListener(psx::HostEventPriority::Input, this);
    }

    ~WindowInput() override { psx::RemoveHostEventListener(psx::HostEventPriority::Input, this); }

    WindowInput(const WindowInput&) = delete;
    WindowInput& operator=(const WindowInput&) = delete;

    void OnEvent(const SDL_Event& ev) override
    {
        if (ev.type == SDL_EVENT_GAMEPAD_ADDED)
        {
            (void)m_pads.Add(static_cast<std::uint32_t>(ev.gdevice.which));
        }
        else if (ev.type == SDL_EVENT_GAMEPAD_REMOVED)
        {
            (void)m_pads.Remove(static_cast<std::uint32_t>(ev.gdevice.which));
        }
        else if (ev.type == SDL_EVENT_KEY_DOWN && !ev.key.repeat)
        {
            const bool alt = (ev.key.mod & SDL_KMOD_ALT) != 0U;
            if (ev.key.key == SDLK_ESCAPE)
            {
                psx::RequestQuit();
            }
            else if (ev.key.key == SDLK_F11 || (alt && ev.key.key == SDLK_RETURN))
            {
                psx::ToggleFullscreen();
            }
            else if (ev.key.key == SDLK_F10)
            {
                m_integer_scale = !m_integer_scale;
                SetAspect(m_integer_scale);
            }
        }
    }

    [[nodiscard]] std::uint16_t PollPort1() const
    {
        if (!psx::IsWindowFocused())
        {
            return 0U;
        }
        psx::PadDeviceState snap{};
        (void)m_pads.Sample(snap);
        return static_cast<std::uint16_t>(psx::PollDefaultKeyboard() |
                                          psx::PadStateToDigital(snap));
    }

private:
    psx::GamepadPool m_pads;
    bool m_integer_scale = false;
};

template <typename Fn>
void FireDueAnchors(const std::vector<core::VBlankAnchor>& anchors, std::vector<bool>& done,
                    const core::DisplayEdgeTracker& display, std::int64_t vblank, Fn&& action)
{
    for (std::size_t i = 0U; i < anchors.size(); ++i)
    {
        const auto base = display.Resolve(anchors[i].event);
        if (!done[i] && base && vblank >= *base + anchors[i].offset)
        {
            done[i] = true;
            action(anchors[i]);
        }
    }
}

struct HeadlessObserver
{
    psx::DigestLogger digest{};
    core::DisplayEdgeTracker display{};
    std::vector<bool> shot_done;
    std::vector<bool> dump_done;
    bool dump_failed = false;

    bool RecordVBlank(const Options& opt, engine::Machine& machine, const engine::VBlankStep& step)
    {
        const auto vblank = static_cast<std::int64_t>(step.vsync);
        digest.RecordVBlank(step.vsync, machine.Audio());
        display.Note(vblank, machine.Frame().display_on);
        FireDueAnchors(
            opt.shots, shot_done, display, vblank,
            [&](const core::VBlankAnchor&)
            {
                const auto dir = opt.out_dir.empty() ? std::filesystem::path(".") : opt.out_dir;
                (void)psx::SaveCapturedFramePng(dir / std::format("shot-{}.png", vblank));
            });
        FireDueAnchors(opt.dump_at, dump_done, display, vblank,
                       [&](const core::VBlankAnchor& a)
                       {
                           dump_failed =
                               !psx::SaveVramPpm(core::FormatAnchorPath(opt.dump_path, a)) ||
                               dump_failed;
                       });
        return !opt.dump_at.empty() && opt.frames <= 0 &&
               std::ranges::all_of(dump_done, [](bool d) { return d; });
    }
};

int RunLoop(const Options& opt, bool integer_scale, const engine::Game& game,
            engine::Machine& machine, psx::CSDL3Video& video)
{
    std::optional<WindowInput> input;
    psx::AudioOut audio;
    auto close_audio = core::MakeScopeExit([&audio] { audio.Close(); });
    if (!opt.headless)
    {
        input.emplace(integer_scale);
        audio.SetOutputMuted(opt.mute_audio);
        (void)audio.Open();
    }
    HeadlessObserver obs{.shot_done = std::vector<bool>(opt.shots.size(), false),
                         .dump_done = std::vector<bool>(opt.dump_at.size(), false)};
    if (opt.headless && !opt.digest_log.empty() && !obs.digest.Open(opt.digest_log))
    {
        return 1;
    }

    psx::PacedLoop loop(game.is_pal);
    while (!psx::QuitRequested())
    {
        psx::PacedPlan plan{.vblanks = 1U};
        if (!opt.headless)
        {
            psx::PollHostEvents();
            psx::ApplyPendingHostFullscreen();
            plan = loop.BeginTick();
            if (plan.slept || plan.vblanks == 0U)
            {
                continue;
            }
        }
        bool running = true;
        for (unsigned i = 0U; i < plan.vblanks && running; ++i)
        {
            const engine::VBlankStep step =
                machine.RunVBlank({.port1 = input ? input->PollPort1() : std::uint16_t{0U}});
            if (!step.running)
            {
                running = false;
                break;
            }
            const bool dumps_done = opt.headless ? obs.RecordVBlank(opt, machine, step)
                                                 : (audio.PushVBlank(machine.Audio()), false);
            running = !dumps_done &&
                      (opt.frames <= 0 || static_cast<std::int64_t>(step.vsync) < opt.frames);
        }
        (void)loop.EndTick(video, plan, opt.headless, true);
        if (!running)
        {
            break;
        }
    }
    obs.digest.Close();
    return obs.dump_failed ? 1 : 0;
}

int RunApp(int argc, char** argv)
{
    const Options opt = ParseOptions(argc, argv);
    if (opt.help)
    {
        std::fputs(HelpText(argc > 0 ? argv[0] : "bof3-chocolate").c_str(), stdout);
        return 0;
    }
    if (opt.headless)
    {
        SDL_setenv_unsafe(SDL_HINT_VIDEO_DRIVER, "offscreen", 1);
    }

    const engine::Game& game = bof3::GameDescriptor();
    const std::filesystem::path exe_dir = psx::ExecutableDir();
    const std::filesystem::path cfg_dir = psx::ResolveConfigDir(game.config_name, "chocolate.cfg");
    const Config cfg = LoadConfig(opt, exe_dir, cfg_dir);

    std::error_code ec;
    const char* env_disc = core::GetEnv("BOF3_DISC");
    const std::array<std::filesystem::path, 5> candidates = {
        opt.disc, env_disc != nullptr ? std::filesystem::path(env_disc) : std::filesystem::path{},
        cfg.disc, exe_dir, std::filesystem::current_path(ec)};
    const auto disc = psx::LocateDisc(candidates, game.boot_exe);
    if (!disc || !psx::VerifyDisc(*disc, game.serial, game.boot_exe).ok)
    {
        core::Log::Error("disc", "no valid {} ({}) disc found; pass --disc <path>", game.title,
                         game.serial);
        return kUsageExitCode;
    }

    const bool integer_scale = opt.integer_scale.value_or(cfg.integer_scale);
    psx::SetHeadlessMode(opt.headless);
    const std::string title = std::format("{} (Chocolate)", game.title);
    psx::SetWindowTitle(title.c_str());
    SetAspect(integer_scale);
    psx::SetVsyncMode(opt.headless ? psx::kVsyncLimitless : psx::kVsyncAuto);
    if (!opt.headless && opt.fullscreen.value_or(cfg.fullscreen))
    {
        psx::SetFullscreen(true);
    }

    psx::CSDL3Video& video = psx::DefaultVideo();
    auto machine = engine::Machine::Create(*disc, game, video);
    if (!machine)
    {
        core::Log::Error("game", "failed to start machine");
        psx::ShutdownPlatform();
        return 1;
    }
    psx::ConfigureMemCards(psx::ResolveSaveDir(cfg_dir, opt.headless));

    const int status = RunLoop(opt, integer_scale, game, *machine, video);
    machine.reset();
    psx::ShutdownPlatform();
    core::Log::Close();
    return status;
}

} // namespace
} // namespace chocolate

int main(int argc, char** argv)
{
    return chocolate::RunApp(argc, argv);
}
