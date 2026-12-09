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

} // namespace

int main()
{
    const char* disc_env = core::GetEnv("BOF3_DISC");
    if (disc_env == nullptr || disc_env[0] == '\0')
    {
        std::printf("chocolate_parity_test: skipped (BOF3_DISC unset)\n");
        return kSkipExitCode;
    }
    const std::array<std::filesystem::path, 1> candidates = {std::filesystem::path(disc_env)};
    const engine::Game& game = bof3::GameDescriptor();
    const auto disc = psx::LocateDisc(candidates, game.boot_exe);
    if (!disc || !psx::VerifyDisc(*disc, game.serial, game.boot_exe).ok)
    {
        std::fprintf(stderr, "chocolate_parity_test: invalid disc %s\n", disc_env);
        return 1;
    }

    chocolate::ApplyFaithfulDefaults(false, "Breath of Fire III (Chocolate)");
    psx::SetHeadlessMode(true);
    psx::SetVsyncMode(psx::kVsyncLimitless);

    psx::CSDL3Video& video = psx::DefaultVideo();
    auto machine = engine::Machine::Create(*disc, game, video);
    if (!machine)
    {
        std::fprintf(stderr, "chocolate_parity_test: Machine::Create failed\n");
        psx::ShutdownPlatform();
        return 1;
    }
    psx::ConfigureMemCards({});

    psx::DigestLogger digest;
    const char* digest_path = core::GetEnv("BOF3_CHOCOLATE_DIGEST");
    if (digest_path != nullptr && digest_path[0] != '\0' && !digest.Open(digest_path))
    {
        std::fprintf(stderr, "chocolate_parity_test: failed to open %s\n", digest_path);
        machine.reset();
        psx::ShutdownPlatform();
        return 1;
    }

    const std::int64_t max_frames = EnvInt("BOF3_CHOCOLATE_FRAMES", kDefaultFrames);
    const std::int64_t shot_frame = EnvInt("BOF3_CHOCOLATE_SHOT_FRAME", kDefaultShotFrame);
    const char* shot_path = core::GetEnv("BOF3_CHOCOLATE_SHOT");
    bool shot_ok = (shot_path == nullptr || shot_path[0] == '\0');
    bool saw_display = false;

    for (std::int64_t i = 0; i < max_frames; ++i)
    {
        const engine::VBlankStep step = machine->RunVBlank({});
        if (!step.running)
        {
            break;
        }
        digest.RecordVBlank(step.vsync, machine->Audio());
        video.Present(true);
        if (machine->Frame().display_on)
        {
            saw_display = true;
        }
        if (!shot_ok && static_cast<std::int64_t>(step.vsync) >= shot_frame)
        {
            shot_ok = psx::SaveCapturedFramePng(shot_path);
        }
    }

    digest.Close();
    machine.reset();
    psx::ShutdownPlatform();

    if (!saw_display || !shot_ok)
    {
        std::fprintf(stderr, "chocolate_parity_test: failed (saw_display=%d shot_ok=%d)\n",
                     saw_display ? 1 : 0, shot_ok ? 1 : 0);
        return 1;
    }
    std::printf("chocolate_parity_test: passed (%lld VBlanks)\n",
                static_cast<long long>(max_frames));
    return 0;
}
