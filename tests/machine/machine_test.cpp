#include "game/game.h"
#include "psx/address_space.h"
#include "psx/arena.h"
#include "psx/audio.h"
#include "psx/cd.h"
#include "psx/disc.h"
#include "psx/snapshot.h"
#include "psx/video.h"

#include "core/hash.h"
#include "frontend/host.h"
#include "frontend/video_sdl3.h"
#include "machine/game.h"
#include "machine/machine.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <span>
#include <vector>

#define CHECK(expr) ::engine::test::Check((expr), #expr, __FILE__, __LINE__)

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    std::size_t Psx_SndSnapshotSize(void);
    int Psx_SndCaptureSnapshot(void* dst, std::size_t size);
    int Psx_SndRestoreSnapshot(const void* src, std::size_t size);
}

// NOLINTEND(readability-identifier-naming)

namespace engine::test
{
namespace
{
constexpr int kSkipExitCode = 77;
constexpr int kTotalVBlanks = 600;
constexpr int kSnapshotAfterVBlanks = 300;
constexpr int kBoundarySearchLimit = 60;

int g_failures = 0;

void Check(bool ok, const char* expr, const char* file, int line)
{
    if (!ok)
    {
        std::fprintf(stderr, "%s:%d: FAILED: %s\n", file, line, expr);
        ++g_failures;
    }
}

struct RunResult
{
    std::uint64_t ram_hash = 0;
    std::uint64_t audio_hash = core::kFnv1a64OffsetBasis;
    std::uint64_t snapshot_vsync = 0;
    std::uint64_t snapshot_audio_hash = core::kFnv1a64OffsetBasis;
    std::vector<std::uint8_t> mid_snapshot;
};

std::uint64_t HashRam()
{
    std::vector<std::uint8_t> ram;
    (void)psx::ActiveArenas()->CaptureSnapshot(ram);
    return core::Fnv1a64(ram);
}

std::uint64_t UpdateAudioHash(std::uint64_t state, std::span<const std::int16_t> pcm)
{
    const std::span<const std::uint8_t> bytes(reinterpret_cast<const std::uint8_t*>(pcm.data()),
                                              pcm.size_bytes());
    return core::Fnv1a64Update(state, bytes);
}

void VerifyHostPointerFallbackRejected(const machine::Machine& machine)
{
    const auto heap_word = std::make_unique<std::uint64_t>(0U);
    CHECK(psx::PackableGuestAddress(heap_word.get()) == 0U);
    (void)psx::EncodeGpuTagAddress(heap_word.get());
    CHECK(psx::HasGpuTagHostFallback());
    std::vector<std::uint8_t> rejected;
    CHECK(machine.Snapshot(rejected) == psx::SnapshotError::InvalidPayload);
    psx::ClearGpuTagHostFallback();
    CHECK(!psx::HasGpuTagHostFallback());
}

bool StepToSnapshotBoundary(machine::Machine& machine)
{
    for (int i = 0; i < kBoundarySearchLimit && !machine.CanSnapshot(); ++i)
    {
        if (!machine.RunVBlank(machine::Pads{}).running)
        {
            return false;
        }
    }
    return machine.CanSnapshot();
}

bool RunFreshMachine(psx::IDiscSource& disc, const machine::Game& game, psx::IVideo& video,
                     bool capture_mid, RunResult& out)
{
    auto machine = machine::Machine::Create(disc, game, video);
    CHECK(machine != nullptr);
    if (!machine)
    {
        return false;
    }
    CHECK(machine::Machine::Create(disc, game, video) == nullptr);

    out = RunResult{};
    for (int i = 0; i < kTotalVBlanks; ++i)
    {
        const machine::VBlankStep step = machine->RunVBlank(machine::Pads{});
        if (!step.running)
        {
            CHECK(step.running);
            return false;
        }
        out.audio_hash = UpdateAudioHash(out.audio_hash, machine->Audio());
        if (capture_mid && out.mid_snapshot.empty() && i + 1 >= kSnapshotAfterVBlanks &&
            machine->CanSnapshot())
        {
            CHECK(machine->Snapshot(out.mid_snapshot) == psx::SnapshotError::Ok);
            CHECK(!out.mid_snapshot.empty());
            out.snapshot_vsync = machine->VSync();
            out.snapshot_audio_hash = out.audio_hash;
            VerifyHostPointerFallbackRejected(*machine);
        }
    }
    out.ram_hash = HashRam();
    return true;
}

void VerifyRestoreDeterminism(psx::IDiscSource& disc, const machine::Game& game, psx::IVideo& video,
                              const RunResult& ref)
{
    auto machine = machine::Machine::Create(disc, game, video);
    CHECK(machine != nullptr);
    if (!machine)
    {
        return;
    }
    std::uint64_t second_audio = core::kFnv1a64OffsetBasis;
    for (int i = 0; i < kTotalVBlanks; ++i)
    {
        const machine::VBlankStep step = machine->RunVBlank(machine::Pads{});
        CHECK(step.running);
        second_audio = UpdateAudioHash(second_audio, machine->Audio());
    }
    CHECK(HashRam() == ref.ram_hash);
    CHECK(second_audio == ref.audio_hash);

    CHECK(StepToSnapshotBoundary(*machine));
    CHECK(machine->Restore(ref.mid_snapshot) == psx::SnapshotError::Ok);
    CHECK(machine->VSync() == ref.snapshot_vsync);

    std::uint64_t restored_audio = ref.snapshot_audio_hash;
    const int remaining = kTotalVBlanks - static_cast<int>(ref.snapshot_vsync);
    for (int i = 0; i < remaining; ++i)
    {
        const machine::VBlankStep step = machine->RunVBlank(machine::Pads{});
        CHECK(step.running);
        restored_audio = UpdateAudioHash(restored_audio, machine->Audio());
    }
    CHECK(HashRam() == ref.ram_hash);
    CHECK(restored_audio == ref.audio_hash);
}

int RunMachineBoundaryTest()
{
    const char* env_disc = std::getenv("BOF3_DISC");
    if (env_disc == nullptr || env_disc[0] == '\0')
    {
        std::printf("machine_test: skipped (BOF3_DISC not set)\n");
        return kSkipExitCode;
    }
    const std::filesystem::path disc_path(env_disc);
    if (!std::filesystem::exists(disc_path))
    {
        std::printf("machine_test: skipped (disc not found: %s)\n", env_disc);
        return kSkipExitCode;
    }

    psx::SetSndSnapshotHooks(&Psx_SndSnapshotSize, &Psx_SndCaptureSnapshot,
                             &Psx_SndRestoreSnapshot);
    frontend::SetHeadlessMode(true);
    psx::SetFastCdLoad(true);

    const machine::Game& game = bof3::GameDescriptor();
    const std::array<std::filesystem::path, 1> candidates{disc_path};
    const auto disc = psx::LocateDisc(candidates, game.boot_exe);
    CHECK(disc != nullptr);
    if (!disc)
    {
        return 1;
    }

    frontend::CSDL3Video& video = frontend::DefaultVideo();
    RunResult run1;
    if (RunFreshMachine(*disc, game, video, /*capture_mid=*/true, run1))
    {
        CHECK(!run1.mid_snapshot.empty());
        VerifyRestoreDeterminism(*disc, game, video, run1);
    }

    frontend::ShutdownPlatform();
    if (g_failures != 0)
    {
        std::fprintf(stderr, "machine_test: %d failure(s)\n", g_failures);
        return 1;
    }
    std::printf("machine_test: passed (ram=%016llx audio=%016llx)\n",
                static_cast<unsigned long long>(run1.ram_hash),
                static_cast<unsigned long long>(run1.audio_hash));
    return 0;
}

} // namespace
} // namespace engine::test

int main()
{
    return engine::test::RunMachineBoundaryTest();
}
