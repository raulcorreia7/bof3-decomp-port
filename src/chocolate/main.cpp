#include "game/game.h"
#include "psx/disc.h"
#include "psx/memcard.h"

#include "chocolate/config.h"
#include "core/log.h"
#include "core/raii.h"
#include "frontend/audio_out.h"
#include "frontend/host.h"
#include "frontend/pad_input.h"
#include "frontend/video_sdl3.h"
#include "machine/game.h"
#include "machine/machine.h"
#include "platform/platform.h"

#include <array>
#include <cstdio>
#include <filesystem>
#include <format>
#include <memory>
#include <string>
#include <string_view>
#include <system_error>

namespace chocolate
{
namespace
{

constexpr int kUsageExitCode = 2;

void ConfigureCards(const Config& cfg, const std::filesystem::path& cfg_dir)
{
    psx::ConfigureMemCards(psx::ResolveSaveDir(cfg_dir, false));
    if (!cfg.card1.empty())
    {
        psx::SetMemCardPath(0, cfg.card1);
    }
    if (!cfg.card2.empty())
    {
        psx::SetMemCardPath(1, cfg.card2);
    }
}

void RunPaced(const machine::Game& game, machine::Machine& machine, frontend::CSDL3Video& video)
{
    frontend::DefaultPadHost input;
    frontend::AudioOut audio;
    auto close_audio = core::MakeScopeExit([&audio] { audio.Close(); });
    (void)audio.Open();

    frontend::PacedLoop loop(game.is_pal);
    while (!frontend::QuitRequested())
    {
        frontend::PollHostEvents();
        frontend::ApplyPendingHostFullscreen();
        const frontend::PacedPlan plan = loop.BeginTick();
        if (plan.slept || plan.vblanks == 0U)
        {
            continue;
        }
        bool running = true;
        for (unsigned i = 0U; i < plan.vblanks && running; ++i)
        {
            const machine::VBlankStep step = machine.RunVBlank({.port1 = input.PollPort1()});
            running = step.running;
            if (running)
            {
                audio.PushVBlank(machine.Audio());
            }
        }
        (void)loop.EndTick(video, plan, false, true);
        if (!running)
        {
            break;
        }
    }
}

std::unique_ptr<psx::IDiscSource> ResolveDisc(const Options& opt, const Config& cfg,
                                              const std::filesystem::path& exe_dir,
                                              const machine::Game& game)
{
    std::error_code ec;
    const char* env_disc = core::GetEnv("BOF3_DISC");
    const std::array<std::filesystem::path, 5> candidates = {
        opt.disc, env_disc != nullptr ? std::filesystem::path(env_disc) : std::filesystem::path{},
        cfg.disc, exe_dir, std::filesystem::current_path(ec)};
    auto disc = psx::LocateDisc(candidates, game.boot_exe);
    if (!disc || !psx::VerifyDisc(*disc, game.serial, game.boot_exe).ok)
    {
        return nullptr;
    }
    return disc;
}

int ReportInitFailure(std::string_view title)
{
    const std::string_view err = frontend::LastHostInitError();
    frontend::ShowHostErrorDialog(title,
                                  err.empty() ? "Vulkan graphics driver is unavailable." : err);
    frontend::ShutdownPlatform();
    return 1;
}

int RunApp(int argc, char** argv)
{
    const Options opt = ParseOptions(argc, argv);
    const char* exe = argc > 0 ? argv[0] : "bof3-chocolate";
    if (opt.help || opt.invalid)
    {
        std::fputs(HelpText(exe).c_str(), opt.invalid ? stderr : stdout);
        return opt.invalid ? kUsageExitCode : 0;
    }
    if (opt.version)
    {
        std::fputs(VersionText().c_str(), stdout);
        return 0;
    }
    const machine::Game& game = bof3::GameDescriptor();
    const std::filesystem::path exe_dir = frontend::ExecutableDir();
    const std::filesystem::path cfg_dir =
        frontend::ResolveConfigDir(game.config_name, "chocolate.cfg");
    const Config cfg = LoadConfig(exe_dir, cfg_dir);
    auto disc = ResolveDisc(opt, cfg, exe_dir, game);
    if (!disc)
    {
        core::Log::Error("disc", "no valid {} ({}) disc found; pass <DISC> path", game.title,
                         game.serial);
        return kUsageExitCode;
    }
    ApplyFaithfulDefaults(opt.fullscreen || cfg.fullscreen,
                          std::format("{} (Chocolate)", game.title));
    if (!frontend::InitHostPlatform())
    {
        return ReportInitFailure(game.title);
    }
    frontend::CSDL3Video& video = frontend::DefaultVideo();
    auto machine = machine::Machine::Create(*disc, game, video);
    if (!machine)
    {
        return ReportInitFailure(game.title);
    }
    ConfigureCards(cfg, cfg_dir);
    RunPaced(game, *machine, video);
    machine.reset();
    frontend::ShutdownPlatform();
    core::Log::Close();
    return 0;
}

} // namespace
} // namespace chocolate

int main(int argc, char** argv)
{
    return chocolate::RunApp(argc, argv);
}
