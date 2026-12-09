#include "game/game.h"
#include "psx/disc.h"
#include "psx/memcard.h"

#include "chocolate/config.h"
#include "frontend/digest_log.h"
#include "frontend/host.h"
#include "frontend/video_sdl3.h"
#include "machine/game.h"
#include "machine/machine.h"
#include "platform/platform.h"

#include <array>
#include <charconv>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <string_view>
#include <utility>

namespace
{

constexpr int kSkipExitCode = 77;
constexpr std::int64_t kDefaultFrames = 960;
constexpr std::int64_t kDefaultShotFrame = 920;

std::int64_t EnvInt(const char* name, std::int64_t fallback)
{
    const char* raw = core::GetEnv(name);
    if (raw == nullptr || raw[0] == '\0')
    {
        return fallback;
    }
    std::int64_t val = fallback;
    const std::string_view sv(raw);
    (void)std::from_chars(sv.data(), sv.data() + sv.size(), val);
    return val;
}

bool HasEnv(const char* val) noexcept
{
    return val != nullptr && val[0] != '\0';
}

bool RunParityLoop(machine::Machine& machine, frontend::CSDL3Video& video,
                   frontend::DigestLogger& digest, std::int64_t max_frames, std::int64_t shot_frame,
                   const char* shot_path)
{
    bool shot_ok = !HasEnv(shot_path);
    bool saw_display = false;
    for (std::int64_t i = 0; i < max_frames; ++i)
    {
        const machine::VBlankStep step = machine.RunVBlank({});
        if (!step.running)
        {
            break;
        }
        digest.RecordVBlank(step.vsync, machine.Audio());
        video.Present(true);
        saw_display = saw_display || machine.Frame().display_on;
        if (!shot_ok && std::cmp_greater_equal(step.vsync, shot_frame))
        {
            shot_ok = frontend::SaveCapturedFramePng(shot_path);
        }
    }
    return saw_display && shot_ok;
}

} // namespace

int main()
{
    const char* disc_env = core::GetEnv("BOF3_DISC");
    if (!HasEnv(disc_env))
    {
        std::printf("chocolate_parity_test: skipped (BOF3_DISC unset)\n");
        return kSkipExitCode;
    }
    const std::array<std::filesystem::path, 1> candidates = {std::filesystem::path(disc_env)};
    const machine::Game& game = bof3::GameDescriptor();
    const auto disc = psx::LocateDisc(candidates, game.boot_exe);
    if (!disc || !psx::VerifyDisc(*disc, game.serial, game.boot_exe).ok)
    {
        std::fprintf(stderr, "chocolate_parity_test: invalid disc %s\n", disc_env);
        return 1;
    }

    chocolate::ApplyFaithfulDefaults(false, "Breath of Fire III (Chocolate)");
    frontend::SetHeadlessMode(true);
    frontend::SetVsyncMode(frontend::kVsyncLimitless);

    frontend::CSDL3Video& video = frontend::DefaultVideo();
    auto machine = machine::Machine::Create(*disc, game, video);
    if (!machine)
    {
        frontend::ShutdownPlatform();
        return 1;
    }
    psx::ConfigureMemCards({});

    frontend::DigestLogger digest;
    const char* digest_path = core::GetEnv("BOF3_CHOCOLATE_DIGEST");
    if (HasEnv(digest_path) && !digest.Open(digest_path))
    {
        machine.reset();
        frontend::ShutdownPlatform();
        return 1;
    }

    const std::int64_t max_frames = EnvInt("BOF3_CHOCOLATE_FRAMES", kDefaultFrames);
    const std::int64_t shot_frame = EnvInt("BOF3_CHOCOLATE_SHOT_FRAME", kDefaultShotFrame);
    const bool ok = RunParityLoop(*machine, video, digest, max_frames, shot_frame,
                                  core::GetEnv("BOF3_CHOCOLATE_SHOT"));
    digest.Close();
    machine.reset();
    frontend::ShutdownPlatform();
    return ok ? 0 : 1;
}
