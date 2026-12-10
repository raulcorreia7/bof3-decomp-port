#include "game/game.h"
#include "psx/disc.h"
#include "psx/memcard.h"

#include "chocolate/config.h"
#include "core/fs.h"
#include "frontend/digest_log.h"
#include "frontend/host.h"
#include "frontend/video_sdl3.h"
#include "machine/game.h"
#include "machine/machine.h"
#include "platform/platform.h"
#include <SDL3/SDL_process.h>

#include <array>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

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

bool RunChildProcess(const std::vector<std::string>& argv)
{
    std::vector<const char*> ptrs;
    ptrs.reserve(argv.size() + 1U);
    for (const std::string& arg : argv)
    {
        ptrs.push_back(arg.c_str());
    }
    ptrs.push_back(nullptr);
    SDL_Process* proc = SDL_CreateProcess(ptrs.data(), false);
    if (proc == nullptr)
    {
        std::fprintf(stderr, "chocolate_parity_test: failed to spawn %s\n", argv[0].c_str());
        return false;
    }
    int exit_code = -1;
    const bool waited = SDL_WaitProcess(proc, true, &exit_code);
    SDL_DestroyProcess(proc);
    return waited && exit_code == 0;
}

bool VerifyMemCardCompatibility(const std::filesystem::path& work_dir)
{
    constexpr std::uint8_t kSlotOccupiedFlag = 0x51U;
    constexpr std::uint8_t kPayloadByte = 0x5AU;
    constexpr std::size_t kSlot1Offset = 8192U;
    constexpr std::size_t kSlot1DirOffset = 128U;
    std::vector<std::uint8_t> card(psx::kMemCardSize, 0U);
    card[0] = 'M';
    card[1] = 'C';
    card[kSlot1DirOffset] = kSlotOccupiedFlag;
    card[kSlot1Offset] = 'S';
    card[kSlot1Offset + 1U] = 'C';
    card[kSlot1Offset + 2U] = kPayloadByte;

    psx::CDiskCardStore writer(work_dir);
    if (!writer.Write(0, card))
    {
        return false;
    }
    const std::filesystem::path cfg_path = work_dir / "chocolate.cfg";
    const std::string cfg_text = "card1 = \"" + (work_dir / "card1.mcr").generic_string() + "\"\n";
    const std::span<const std::uint8_t> cfg_bytes(
        reinterpret_cast<const std::uint8_t*>(cfg_text.data()), cfg_text.size());
    if (!core::WriteFileAtomic(cfg_path, cfg_bytes))
    {
        return false;
    }
    const chocolate::Config cfg = chocolate::LoadConfig(work_dir, work_dir);
    if (cfg.card1 != work_dir / "card1.mcr")
    {
        return false;
    }
    psx::CDiskCardStore reader(work_dir);
    reader.SetCardPath(0, cfg.card1);
    std::vector<std::uint8_t> loaded(psx::kMemCardSize, 0U);
    return reader.Read(0, loaded) == psx::CardReadStatus::Ok && loaded == card &&
           psx::IsMemCardImage(loaded) && psx::IsMemCardSlotOccupied(loaded, 1);
}

bool RunBof3ProfileAndCheck(const std::filesystem::path& bof3_bin,
                            const std::filesystem::path& disc_path,
                            const std::vector<std::uint8_t>& ref_bytes,
                            const std::filesystem::path& work_dir, const std::string& frames_str,
                            std::string_view name, bool vanilla)
{
    const std::filesystem::path out_digest = work_dir / (std::string(name) + "_digest.tsv");
    std::vector<std::string> argv = {
        bof3_bin.string(), disc_path.string(), "--headless",   "--mute-audio",
        "--frames",        frames_str,         "--digest-log", out_digest.string(),
    };
    if (vanilla)
    {
        argv.emplace_back("--vanilla");
    }
    else
    {
        argv.emplace_back("--config");
        argv.push_back((work_dir / "no_config.toml").string());
    }
    if (!RunChildProcess(argv))
    {
        std::fprintf(stderr, "chocolate_parity_test: bof3 (%.*s) failed\n",
                     static_cast<int>(name.size()), name.data());
        return false;
    }
    const auto got_bytes = core::ReadFileBytes(out_digest);
    if (!got_bytes || *got_bytes != ref_bytes)
    {
        std::fprintf(stderr, "chocolate_parity_test: digest mismatch for bof3 (%.*s)\n",
                     static_cast<int>(name.size()), name.data());
        return false;
    }
    return true;
}

bool VerifyBof3ProfilesMatchReference(const std::filesystem::path& bof3_bin,
                                      const std::filesystem::path& disc_path,
                                      const std::filesystem::path& ref_digest,
                                      const std::filesystem::path& work_dir,
                                      std::int64_t max_frames)
{
    const auto ref_bytes = core::ReadFileBytes(ref_digest);
    if (!ref_bytes || ref_bytes->empty())
    {
        std::fprintf(stderr, "chocolate_parity_test: missing reference digest\n");
        return false;
    }
    const std::string frames_str = std::to_string(max_frames);
    return RunBof3ProfileAndCheck(bof3_bin, disc_path, *ref_bytes, work_dir, frames_str, "default",
                                  false) &&
           RunBof3ProfileAndCheck(bof3_bin, disc_path, *ref_bytes, work_dir, frames_str, "vanilla",
                                  true);
}

std::filesystem::path ParseBof3BinArg(int argc, char** argv)
{
    for (int i = 1; i + 1 < argc; ++i)
    {
        if (std::string_view(argv[i]) == "--bof3")
        {
            return {argv[i + 1]};
        }
    }
    return {};
}

bool RunChocolateReference(psx::IDiscSource& disc, const machine::Game& game,
                           const std::filesystem::path& ref_digest, std::int64_t max_frames,
                           std::int64_t shot_frame)
{
    chocolate::ApplyFaithfulDefaults(false, "Breath of Fire III (Chocolate)");
    frontend::SetHeadlessMode(true);
    frontend::SetVsyncMode(frontend::kVsyncLimitless);
    if (!frontend::InitHostPlatform())
    {
        frontend::ShutdownPlatform();
        return false;
    }

    frontend::CSDL3Video& video = frontend::DefaultVideo();
    auto machine = machine::Machine::Create(disc, game, video);
    if (!machine)
    {
        frontend::ShutdownPlatform();
        return false;
    }
    psx::ConfigureMemCards({});

    frontend::DigestLogger digest;
    if (!digest.Open(ref_digest))
    {
        machine.reset();
        frontend::ShutdownPlatform();
        return false;
    }

    const bool ok = RunParityLoop(*machine, video, digest, max_frames, shot_frame,
                                  core::GetEnv("BOF3_CHOCOLATE_SHOT"));
    digest.Close();
    machine.reset();
    frontend::ShutdownPlatform();
    return ok;
}

}

int main(int argc, char** argv)
{
    const char* disc_env = core::GetEnv("BOF3_DISC");
    if (!HasEnv(disc_env))
    {
        std::printf("chocolate_parity_test: skipped (BOF3_DISC unset)\n");
        return kSkipExitCode;
    }
    const std::filesystem::path bof3_bin = ParseBof3BinArg(argc, argv);
    const std::array<std::filesystem::path, 1> candidates = {std::filesystem::path(disc_env)};
    const machine::Game& game = bof3::GameDescriptor();
    const auto disc = psx::LocateDisc(candidates, game.boot_exe);
    if (!disc || !psx::VerifyDisc(*disc, game.serial, game.boot_exe).ok)
    {
        std::fprintf(stderr, "chocolate_parity_test: invalid disc %s\n", disc_env);
        return 1;
    }

    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const std::filesystem::path work_dir =
        std::filesystem::temp_directory_path() / ("bof3-parity-" + std::to_string(stamp));
    std::error_code ec;
    std::filesystem::create_directories(work_dir, ec);

    const char* env_digest = core::GetEnv("BOF3_CHOCOLATE_DIGEST");
    const std::filesystem::path ref_digest =
        HasEnv(env_digest) ? std::filesystem::path(env_digest) : (work_dir / "chocolate.tsv");
    const std::int64_t max_frames = EnvInt("BOF3_CHOCOLATE_FRAMES", kDefaultFrames);
    const std::int64_t shot_frame = EnvInt("BOF3_CHOCOLATE_SHOT_FRAME", kDefaultShotFrame);
    bool ok = VerifyMemCardCompatibility(work_dir) &&
              RunChocolateReference(*disc, game, ref_digest, max_frames, shot_frame);
    if (ok && !bof3_bin.empty())
    {
        ok = VerifyBof3ProfilesMatchReference(bof3_bin, std::filesystem::path(disc_env), ref_digest,
                                              work_dir, max_frames);
    }
    std::filesystem::remove_all(work_dir, ec);
    return ok ? 0 : 1;
}
