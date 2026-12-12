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

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <new>
#include <span>
#include <vector>

#if defined(_WIN32) || defined(__SANITIZE_ADDRESS__)
#define BOF3_COUNT_FRAME_ALLOCS 0
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define BOF3_COUNT_FRAME_ALLOCS 0
#else
#define BOF3_COUNT_FRAME_ALLOCS 1
#endif
#else
#define BOF3_COUNT_FRAME_ALLOCS 1
#endif

namespace
{
std::atomic<bool> s_count_allocs{false};
std::atomic<std::size_t> s_alloc_count{0U};
} // namespace

#if BOF3_COUNT_FRAME_ALLOCS
void* operator new(std::size_t size)
{
    if (s_count_allocs.load(std::memory_order_relaxed))
    {
        s_alloc_count.fetch_add(1U, std::memory_order_relaxed);
    }
    void* const ptr = std::malloc(size == 0U ? 1U : size);
    if (ptr == nullptr)
    {
        std::abort();
    }
    return ptr;
}

void* operator new[](std::size_t size)
{
    return ::operator new(size);
}

void* operator new(std::size_t size, std::align_val_t align)
{
    if (s_count_allocs.load(std::memory_order_relaxed))
    {
        s_alloc_count.fetch_add(1U, std::memory_order_relaxed);
    }
    const std::size_t a = std::max(static_cast<std::size_t>(align), alignof(std::max_align_t));
    const std::size_t rounded = ((size == 0U ? 1U : size) + a - 1U) & ~(a - 1U);
    void* const ptr = std::aligned_alloc(a, rounded);
    if (ptr == nullptr)
    {
        std::abort();
    }
    return ptr;
}

void* operator new[](std::size_t size, std::align_val_t align)
{
    return ::operator new(size, align);
}

void operator delete(void* ptr) noexcept
{
    std::free(ptr);
}

void operator delete[](void* ptr) noexcept
{
    std::free(ptr);
}

void operator delete(void* ptr, std::size_t size) noexcept
{
    (void)size;
    std::free(ptr);
}

void operator delete[](void* ptr, std::size_t size) noexcept
{
    (void)size;
    std::free(ptr);
}

void operator delete(void* ptr, std::align_val_t align) noexcept
{
    (void)align;
    std::free(ptr);
}

void operator delete[](void* ptr, std::align_val_t align) noexcept
{
    (void)align;
    std::free(ptr);
}

void operator delete(void* ptr, std::size_t size, std::align_val_t align) noexcept
{
    (void)size;
    (void)align;
    std::free(ptr);
}

void operator delete[](void* ptr, std::size_t size, std::align_val_t align) noexcept
{
    (void)size;
    (void)align;
    std::free(ptr);
}
#endif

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

void VerifySnapshotChunks(const psx::SnapshotReader& reader)
{
    CHECK(reader.FindChunk(psx::kChunkMemCard).has_value());
    CHECK(reader.FindChunk(psx::kChunkLowRam).has_value());
    CHECK(reader.FindChunk(psx::kChunkXa).has_value());
    CHECK(reader.FindChunk(psx::kChunkGpuExt).has_value());
}

void VerifyNoSteadyAllocs(machine::Machine& machine);

void VerifyFailedCapture(machine::Machine& machine)
{
    std::vector<std::uint8_t> rejected;
    psx::SetSndSnapshotHooks(
        &Psx_SndSnapshotSize, +[](void*, std::size_t) -> int { return 0; },
        &Psx_SndRestoreSnapshot);
    CHECK(machine.Snapshot(rejected) == psx::SnapshotError::InvalidPayload);
    CHECK(rejected.empty());
    psx::SetSndSnapshotHooks(&Psx_SndSnapshotSize, &Psx_SndCaptureSnapshot,
                             &Psx_SndRestoreSnapshot);
    CHECK(machine.CanSnapshot());
}

void VerifyInvalidChunks(machine::Machine& machine, const psx::SnapshotReader& reader)
{
    // Missing or version-incompatible chunks must be rejected before mutation,
    // even when the archive has a valid CRC and header.
    const std::uint64_t before_vsync = machine.VSync();
    const auto before_ram = HashRam();
    for (const bool omit_chunk : {false, true})
    {
        psx::SnapshotWriter writer(reader.Header().vsync_count);
        for (const auto& chunk : reader.Chunks())
        {
            if (omit_chunk && chunk.id == psx::kChunkSpu)
            {
                continue;
            }
            const auto version = chunk.id == psx::kChunkSpu ? 99U : chunk.version;
            CHECK(writer.AddChunk(chunk.id, chunk.data, version) == psx::SnapshotError::Ok);
        }
        const auto invalid = writer.Finish();
        CHECK(machine.Restore(invalid) == psx::SnapshotError::InvalidPayload);
        CHECK(machine.VSync() == before_vsync);
        CHECK(HashRam() == before_ram);
        CHECK(machine.CanSnapshot());
    }
}

void VerifyFailedRestore(machine::Machine& machine, const psx::SnapshotReader& reader,
                         std::span<const std::uint8_t> snapshot)
{
    // Reject a backend restore after the snapshot has passed structural validation.
    // The machine must not continue from partially restored state.
    CHECK(StepToSnapshotBoundary(machine));
    CHECK(reader.FindChunk(psx::kChunkSnd).has_value());
    psx::SetSndSnapshotHooks(
        &Psx_SndSnapshotSize, &Psx_SndCaptureSnapshot,
        +[](const void*, std::size_t) -> int { return 0; });
    CHECK(machine.Restore(snapshot) == psx::SnapshotError::InvalidPayload);
    psx::SetSndSnapshotHooks(&Psx_SndSnapshotSize, &Psx_SndCaptureSnapshot,
                             &Psx_SndRestoreSnapshot);
    CHECK(!machine.CanSnapshot());
    CHECK(!machine.RunVBlank(machine::Pads{}).running);
    CHECK(machine.Audio().empty());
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
    psx::SnapshotReader reader;
    CHECK(psx::SnapshotReader::Open(ref.mid_snapshot, reader) == psx::SnapshotError::Ok);
    VerifySnapshotChunks(reader);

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
    VerifyFailedCapture(*machine);
    VerifyInvalidChunks(*machine, reader);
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
    VerifyNoSteadyAllocs(*machine);

    VerifyFailedRestore(*machine, reader, ref.mid_snapshot);
}

void VerifyNoSteadyAllocs(machine::Machine& machine)
{
    constexpr int kSteadyWindow = 120;
    s_alloc_count.store(0U, std::memory_order_relaxed);
    s_count_allocs.store(true, std::memory_order_release);
    for (int i = 0; i < kSteadyWindow; ++i)
    {
        const machine::VBlankStep step = machine.RunVBlank(machine::Pads{});
        CHECK(step.running);
    }
    s_count_allocs.store(false, std::memory_order_release);
    const std::size_t steady_allocs = s_alloc_count.load(std::memory_order_relaxed);
    if (steady_allocs != 0U)
    {
        std::fprintf(stderr, "machine_test: %zu steady-state allocations over %d VBlanks\n",
                     steady_allocs, kSteadyWindow);
    }
    CHECK(steady_allocs == 0U);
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
