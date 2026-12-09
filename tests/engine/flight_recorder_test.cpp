#include "core/fs.h"
#include "core/log.h"
#include "engine/build_info.h"
#include "engine/crash_reporter.h"
#include "engine/keybindings.h"
#include "platform/platform.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <ios>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <vector>

#if CORE_PLATFORM_LINUX || CORE_PLATFORM_MACOS
#include <csignal>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#define CHECK(expr) ::engine::test::Check((expr), #expr, __FILE__, __LINE__)

namespace engine::test
{
namespace
{

int s_failures = 0;

void Check(bool ok, const char* what, const char* file, int line)
{
    if (!ok)
    {
        std::fprintf(stderr, "%s:%d: FAILED: %s\n", file, line, what);
        ++s_failures;
    }
}

std::filesystem::path MakeTempDir(std::string_view tag)
{
    const auto now = std::chrono::steady_clock::now().time_since_epoch().count();
    const std::filesystem::path dir =
        std::filesystem::temp_directory_path() /
        ("bof3_flight_test_" + std::string(tag) + "_" + std::to_string(now));
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir, ec);
    return dir;
}

std::string ReadText(const std::filesystem::path& path)
{
    std::ifstream in(path, std::ios::binary);
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

void TestInputRoundTrip()
{
    const std::filesystem::path dir = MakeTempDir("roundtrip");
    CCrashReporter recorder;
    recorder.Start(CrashReporterConfig{
        .crash_root = dir,
        .executable = "bof3",
        .disc = "game.cue",
        .hang_timeout_seconds = 0,
        .install_handlers = false,
    });

    constexpr std::array<std::uint16_t, 12> kExpected = {
        0x0000U, 0x0000U, 0x0008U, 0x0008U, 0x4000U, 0x4000U,
        0x4000U, 0x0000U, 0x0010U, 0x0010U, 0x4010U, 0x4010U,
    };
    for (std::size_t v = 0; v < kExpected.size(); ++v)
    {
        recorder.RecordVBlank(static_cast<std::uint64_t>(v), kExpected[v]);
    }
    CHECK(recorder.RecordedSpanCount() == 4U);

    const std::string text = recorder.FormatInputScript();
    InputScript parsed{};
    std::string bad;
    CHECK(ParseInputScript(text, parsed, bad));
    for (std::size_t v = 0; v < kExpected.size(); ++v)
    {
        const std::uint16_t got = SampleInputScript(parsed, static_cast<std::int64_t>(v), nullptr);
        CHECK(got == kExpected[v]);
    }
    recorder.Stop();
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

void VerifyDumpBundle(const std::filesystem::path& bundle,
                      const std::vector<std::uint8_t>& expected_snap)
{
    const std::string input_text = ReadText(bundle / "input.txt");
    InputScript parsed{};
    std::string bad;
    CHECK(ParseInputScript(input_text, parsed, bad));
    CHECK(SampleInputScript(parsed, 1, nullptr) == 0x0008U);
    CHECK(SampleInputScript(parsed, 3, nullptr) == 0x4000U);

    const auto snap_bytes = core::ReadFileBytes(bundle / "snapshot.bin");
    CHECK(snap_bytes.has_value() && *snap_bytes == expected_snap);

    const std::string log_text = ReadText(bundle / "log.txt");
    CHECK(log_text.find("flight recorder breadcrumb") != std::string::npos);

    const std::string bt_text = ReadText(bundle / "backtrace.txt");
    const BuildInfo& build = GetBuildInfo();
    CHECK(bt_text.find("reason: SIGSEGV") != std::string::npos);
    CHECK(bt_text.find("frame: 42") != std::string::npos);
    CHECK(bt_text.find(std::string("commit: ") + build.git_commit) != std::string::npos);
    CHECK(bt_text.find(std::string("build_type: ") + build.build_type) != std::string::npos);
    CHECK(bt_text.find(std::string("compiler: ") + build.compiler) != std::string::npos);
    CHECK(bt_text.find("internal_res: 3x") != std::string::npos);
    CHECK(bt_text.find("fast_cd_load: true") != std::string::npos);
    CHECK(bt_text.find("speed: ff 4x") != std::string::npos);
    CHECK(bt_text.find("cheats: no_encounters=true, exp=2x, zenny=3x, drop=5x") !=
          std::string::npos);
    CHECK(bt_text.find("vanilla: false") != std::string::npos);
    CHECK(bt_text.find("emi/world00/area024/14") != std::string::npos);
    CHECK(bt_text.find("12345678") != std::string::npos);
#if CORE_PLATFORM_LINUX
    CHECK(bt_text.find("build_id: ") != std::string::npos);
    CHECK(bt_text.find("module_base: 0x") != std::string::npos);
#endif

    const std::string replay_text = ReadText(bundle / "replay.txt");
    CHECK(replay_text.find("--disc \"/discs/Breath of Fire III (USA).cue\"") != std::string::npos);
    CHECK(replay_text.find("--input \"") != std::string::npos);
    CHECK(replay_text.find("--frames 102") != std::string::npos);
}

void TestDumpBundleAndIdempotency()
{
    const std::filesystem::path dir = MakeTempDir("bundle");
    const std::filesystem::path record_out = dir / "clean_input.txt";
    CCrashReporter recorder;
    recorder.Start(CrashReporterConfig{
        .crash_root = dir,
        .executable = "/opt/bof3/bof3",
        .disc = "/discs/Breath of Fire III (USA).cue",
        .record_input_out = record_out,
        .hang_timeout_seconds = 0,
        .install_handlers = false,
        .settings =
            CrashRuntimeSettings{
                .internal_res = 3U,
                .fast_cd_load = true,
                .vanilla = false,
                .unthrottled = false,
                .fast_forward_active = true,
                .fast_forward_uncapped = false,
                .fast_forward_speed = 4U,
                .cheat_no_encounters = true,
                .cheat_exp_mult = 2,
                .cheat_zenny_mult = 3,
                .cheat_drop_mult = 5,
            },
    });
    core::Log::Info("test", "flight recorder breadcrumb");
    recorder.SetLoadedImages("exe/slus_004_22, emi/world00/area024/14");
    recorder.RecordVBlank(0U, 0x0000U);
    recorder.RecordVBlank(1U, 0x0008U);
    recorder.RecordVBlank(2U, 0x0008U);
    recorder.RecordVBlank(3U, 0x4000U);
    recorder.NoteFrame(42);

    const std::vector<std::uint8_t> fake_snap = {'B', 'O', 'F', '3', 'S', 'N', 'A', 'P', 1U, 2U};
    recorder.NextSnapshotBuffer() = fake_snap;
    recorder.PublishSnapshot(2U, 20);

    const std::array<std::uintptr_t, 2> fake_stack = {0x12345678U, 0x9ABCDEF0U};
    const std::filesystem::path bundle(recorder.DumpFault("SIGSEGV", fake_stack));
    CHECK(std::filesystem::is_directory(bundle));
    CHECK(recorder.DumpFault("SIGABRT", fake_stack) == bundle.string());
    VerifyDumpBundle(bundle, fake_snap);

    recorder.Stop();
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

std::atomic<bool> s_hang_called{false};

void OnTestHangExit([[maybe_unused]] int status, [[maybe_unused]] const char* reason)
{
    s_hang_called.store(true, std::memory_order_release);
}

void TestHangWatchdog()
{
    const std::filesystem::path dir = MakeTempDir("hang");
    s_hang_called.store(false, std::memory_order_relaxed);
    CCrashReporter recorder;
    recorder.Start(CrashReporterConfig{
        .crash_root = dir,
        .executable = "bof3",
        .disc = "game.cue",
        .hang_timeout_seconds = 1,
        .install_handlers = false,
        .on_hang_exit = &OnTestHangExit,
    });
    recorder.RecordVBlank(0U, 0x0008U);
    recorder.NoteFrame(5);
    recorder.SetPaused(true);
    std::this_thread::sleep_for(std::chrono::milliseconds(1300));
    CHECK(!s_hang_called.load(std::memory_order_acquire));

    recorder.SetPaused(false);
    for (int i = 0; i < 30 && !s_hang_called.load(std::memory_order_acquire); ++i)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    CHECK(s_hang_called.load(std::memory_order_acquire));
    const std::filesystem::path bundle(recorder.LastBundleDir());
    CHECK(std::filesystem::exists(bundle / "input.txt"));
    CHECK(std::filesystem::exists(bundle / "backtrace.txt"));
    CHECK(ReadText(bundle / "backtrace.txt").find("reason: hang") != std::string::npos);

    recorder.Stop();
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

#if CORE_PLATFORM_LINUX || CORE_PLATFORM_MACOS
void TestSignalCrashDump()
{
    const std::filesystem::path dir = MakeTempDir("signal");
    const pid_t pid = fork();
    if (pid == 0)
    {
        CCrashReporter recorder;
        recorder.Start(CrashReporterConfig{
            .crash_root = dir,
            .executable = "bof3",
            .disc = "game.cue",
            .hang_timeout_seconds = 0,
            .install_handlers = true,
        });
        core::Log::Info("test", "before sigabrt");
        recorder.RecordVBlank(10U, 0x4000U);
        recorder.NoteFrame(11);
        auto& snap = recorder.NextSnapshotBuffer();
        snap = {'S', 'N', 'A', 'P'};
        recorder.PublishSnapshot(10U, 11);
        std::raise(SIGABRT);
        _exit(0);
    }
    CHECK(pid > 0);
    int status = 0;
    (void)waitpid(pid, &status, 0);
    CHECK(WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT); // NOLINT(misc-include-cleaner)

    const std::filesystem::path bundle = dir / "crash-SIGABRT-f11-v11";
    CHECK(std::filesystem::exists(bundle / "input.txt"));
    CHECK(std::filesystem::exists(bundle / "snapshot.bin"));
    CHECK(std::filesystem::exists(bundle / "log.txt"));
    CHECK(std::filesystem::exists(bundle / "backtrace.txt"));
    CHECK(std::filesystem::exists(bundle / "replay.txt"));
    CHECK(ReadText(bundle / "input.txt").find("4000@10-11") != std::string::npos);

    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

CORE_NOINLINE int ForcedFlightTestFaultTarget()
{
    volatile int anchor = 1;
    (void)std::raise(SIGSEGV);
    return anchor;
}

void VerifySymbolizedFaultBundle(const std::filesystem::path& dir,
                                 const std::filesystem::path& bundle, std::string_view raw_bt)
{
    const BuildInfo& build = GetBuildInfo();
    CHECK(raw_bt.find(std::string("commit: ") + build.git_commit) != std::string::npos);
    CHECK(raw_bt.find("internal_res: 2x") != std::string::npos);
    CHECK(raw_bt.find("fast_cd_load: true") != std::string::npos);
    CHECK(raw_bt.find("Symbols:") == std::string::npos);

#if CORE_PLATFORM_LINUX
    CCrashReporter next_launch;
    next_launch.Start(CrashReporterConfig{
        .crash_root = dir,
        .hang_timeout_seconds = 0,
        .install_handlers = false,
    });
    next_launch.Stop();

    const std::string decoded_bt = ReadText(bundle / "backtrace.txt");
    CHECK(decoded_bt.find("Symbols:\n") != std::string::npos);
    CHECK(decoded_bt.find("ForcedFlightTestFaultTarget") != std::string::npos);
    CHECK(decoded_bt.find(" + 0x") != std::string::npos);
    CHECK(decoded_bt.find(std::string("commit: ") + build.git_commit) != std::string::npos);

    std::string mismatch_bt(raw_bt);
    const std::size_t id_pos = mismatch_bt.find("build_id: ");
    CHECK(id_pos != std::string::npos);
    const std::size_t line_end = mismatch_bt.find('\n', id_pos);
    mismatch_bt.replace(id_pos, line_end - id_pos, "build_id: 0000000000000000");
    const std::filesystem::path mismatch_file = dir / "mismatch_backtrace.txt";
    const std::span<const std::uint8_t> mismatch_bytes(
        reinterpret_cast<const std::uint8_t*>(mismatch_bt.data()), mismatch_bt.size());
    CHECK(core::WriteFileAtomic(mismatch_file, mismatch_bytes, nullptr));
    std::string mismatch_status;
    CHECK(!SymbolizeCrashBundle(mismatch_file, {}, &mismatch_status));
    CHECK(mismatch_status.find("build-id mismatch") != std::string::npos);
#else
    (void)dir;
    (void)bundle;
#endif
}

void TestForcedFaultSymbolized()
{
    const std::filesystem::path dir = MakeTempDir("symbolize");
    const pid_t pid = fork();
    if (pid == 0)
    {
        CCrashReporter recorder;
        recorder.Start(CrashReporterConfig{
            .crash_root = dir,
            .executable = "bof3",
            .disc = "game.cue",
            .hang_timeout_seconds = 0,
            .install_handlers = true,
            .settings =
                CrashRuntimeSettings{
                    .internal_res = 2U,
                    .fast_cd_load = true,
                },
        });
        recorder.SetLoadedImages("exe/slus_004_22");
        recorder.RecordVBlank(20U, 0x0010U);
        recorder.NoteFrame(21);
        (void)ForcedFlightTestFaultTarget();
        _exit(0);
    }
    CHECK(pid > 0);
    int status = 0;
    (void)waitpid(pid, &status, 0);
    CHECK(WIFSIGNALED(status) && WTERMSIG(status) == SIGSEGV); // NOLINT(misc-include-cleaner)

    const std::filesystem::path bundle = dir / "crash-SIGSEGV-f21-v21";
    const std::string raw_bt = ReadText(bundle / "backtrace.txt");
    VerifySymbolizedFaultBundle(dir, bundle, raw_bt);

    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}
#endif

} // namespace
} // namespace engine::test

int main()
{
    engine::test::TestInputRoundTrip();
    engine::test::TestDumpBundleAndIdempotency();
    engine::test::TestHangWatchdog();
#if CORE_PLATFORM_LINUX || CORE_PLATFORM_MACOS
    engine::test::TestSignalCrashDump();
    engine::test::TestForcedFaultSymbolized();
#endif
    return engine::test::s_failures == 0 ? 0 : 1;
}
