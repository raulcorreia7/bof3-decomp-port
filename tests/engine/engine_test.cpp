#include "psx/address_space.h"
#include "psx/call_hooks.h"
#include "psx/psx_exe.h"
#include "psx/snapshot.h"

#include "core/endian.h"
#include "core/log.h"
#include "core/platform.h"
#include "engine/disc_prompt.h"
#include "engine/game.h"
#include "engine/images.h"
#include "engine/keybindings.h"
#include "engine/options.h"
#include "engine/overlay_registry.h"
#include "engine/save_states.h"
#if CORE_PTR32
#include "psx/memory.h"

#include "engine/call_redirect.h"
#endif

#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <ios>
#include <iterator>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#if CORE_PTR32 && !defined(_WIN32)
#include <fcntl.h>
#include <sys/types.h>
#include <sys/wait.h> // IWYU pragma: keep
#include <unistd.h>
#endif

#define CHECK(expr) ::engine::test::Check((expr), #expr, __FILE__, __LINE__)

namespace engine::test
{
inline int g_failures = 0;

inline void Check(bool ok, const char* what, const char* file, int line)
{
    if (ok)
    {
        return;
    }
    std::fprintf(stderr, "%s:%d: FAILED: %s\n", file, line, what);
    ++g_failures;
}

void TestPsxExe();
void TestProgramImages();
void TestOptions();

namespace
{
constexpr std::uint32_t kWindow = 0x80100000U;
constexpr std::uint32_t kFunctionSize = 16;
#if CORE_PTR32 && !defined(_WIN32)
constexpr int kUnservedExitStatus = 3;
#endif
}

const void* NoBody(std::uint32_t address)
{
    return reinterpret_cast<const void*>(static_cast<std::uintptr_t>(address));
}

int CallResolved(std::uint32_t address)
{
    const void* fn = psx::ResolveNativeFunction(address);
    return fn ? reinterpret_cast<int (*)()>(const_cast<void*>(fn))() : -1;
}

#if CORE_PTR32
int CallAt(std::uint32_t address)
{
    return reinterpret_cast<int (*)()>(static_cast<std::uintptr_t>(address))();
}

#if CORE_PTR32 && !defined(_WIN32)
int ExitStatusOfCall(std::uint32_t address)
{
    const pid_t child = fork();
    if (child == 0)
    {
        const int null = open("/dev/null", O_WRONLY);
        if (null >= 0)
        {
            dup2(null, STDERR_FILENO);
            close(null);
        }
        CallAt(address);
        _exit(0);
    }

    int status = 0;
    waitpid(child, &status, 0);
    // NOLINTBEGIN(misc-include-cleaner)
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    // NOLINTEND(misc-include-cleaner)
}
#endif
#endif

namespace
{
constexpr std::size_t kHeaderSize = 0x800;
constexpr std::size_t kFieldsOffset = 0x10;
constexpr std::uint32_t kLoadAddress = 0x80010000U;
constexpr std::uint32_t kTextSize = 0x10;
constexpr std::uint8_t kFill = 0xAB;

}

void TestPsxExe()
{
    std::vector<std::uint8_t> file(kHeaderSize + kTextSize, 0);
    std::memcpy(file.data(), "PS-X EXE", 8);
    const std::array<std::uint32_t, 4> fields = {kLoadAddress, 0, kLoadAddress, kTextSize};
    std::memcpy(file.data() + kFieldsOffset, fields.data(), sizeof(fields));
    std::memset(file.data() + kHeaderSize, kFill, kTextSize);

    psx::PsxExe exe{};
    CHECK(psx::LoadPsxExe(file, exe));
    CHECK(exe.pc0 == kLoadAddress && exe.t_addr == kLoadAddress && exe.t_size == kTextSize);
    CHECK(psx::HostPointer(kLoadAddress + kTextSize - 1)[0] == kFill);

    file[0] = 'X';
    CHECK(!psx::LoadPsxExe(file, exe));
}

namespace
{
constexpr std::uint32_t kTable = 0x80120000U;
#if CORE_PTR32 && !defined(_WIN32)
constexpr std::uint32_t kMidFunction = 8;
#endif
constexpr std::uint32_t kCodeSize = 2 * kFunctionSize;
constexpr std::uint32_t kFirstWordA = 0x0000000AU;
constexpr std::uint32_t kFirstWordB = 0x0000000BU;
constexpr std::uint32_t kAssetWord = 0x0000000CU;

extern "C" int FirstA()
{
    return 1;
}

extern "C" int SecondA()
{
    return 2;
}

extern "C" int FirstB()
{
    return 3;
}

void CheckFind(const OverlayRegistry& registry, std::span<const ProgramImage> images)
{
    CHECK(registry.Find(kWindow, kFirstWordA) == images.data());
    CHECK(registry.Find(kWindow, kFirstWordB) == &images[1]);
    CHECK(registry.Find(kWindow, 0) == nullptr);
    CHECK(registry.Find(kWindow, kAssetWord) == nullptr);
    CHECK(registry.Find(kWindow + kFunctionSize, kFirstWordA) == nullptr);
    CHECK(registry.Named("b") == &images[1] && registry.Named("c") == nullptr);
}

void CheckFirstImage(OverlayRegistry& registry, const ProgramImage& image)
{
    registry.Activate(image);
    CHECK(registry.IsInstalled(image));
    CHECK(CallResolved(kWindow) == 1);

    const std::uint32_t second = kWindow + kFunctionSize;
    std::memcpy(psx::HostPointer(kTable), &second, sizeof(second));
    std::uint32_t pointer = 0;
    std::memcpy(&pointer, psx::HostPointer(kTable), sizeof(pointer));
    CHECK(CallResolved(pointer) == 2);
#if CORE_PTR32
    CHECK(CallAt(kWindow) == 1);
    CHECK(CallAt(pointer) == 2);
    CHECK(psx::HostPointer(kWindow)[psx::kThunkSize] == psx::kTrapOpcode);
    CHECK(psx::HostPointer(kWindow + kCodeSize - 1)[0] == psx::kTrapOpcode);
#endif
}

void CheckReplacement(OverlayRegistry& registry, std::span<const ProgramImage> images)
{
    registry.ForgetOverlapping(kWindow + kCodeSize, kWindow + (2 * kCodeSize));
    CHECK(registry.IsInstalled(images[0]));

    registry.ForgetOverlapping(kWindow + kCodeSize - 1, kWindow + kCodeSize);
    CHECK(!registry.IsInstalled(images[0]));
    registry.Activate(images[1]);
    CHECK(registry.IsInstalled(images[1]));
    CHECK(CallResolved(kWindow) == 3);
    CHECK(psx::ResolveNativeFunction(kWindow + kFunctionSize) == nullptr);
    CHECK(registry.MissingBodies().size() == 1);

#if CORE_PTR32
    CHECK(CallAt(kWindow) == 3);
#if !defined(_WIN32)
    CHECK(ExitStatusOfCall(kWindow + kMidFunction) == kUnservedExitStatus);
    CHECK(ExitStatusOfCall(kWindow + kFunctionSize) == kUnservedExitStatus);
#endif
#endif
}

void CheckForgotten(OverlayRegistry& registry, std::span<const ProgramImage> images)
{
    registry.ForgetOverlapping(kWindow, kWindow + 1);
    CHECK(!registry.IsInstalled(images[0]) && !registry.IsInstalled(images[1]));
    CHECK(psx::ResolveNativeFunction(kWindow) == nullptr);
#if CORE_PTR32
    CHECK(psx::HostPointer(kWindow)[0] == psx::kTrapOpcode);
#if !defined(_WIN32)
    CHECK(ExitStatusOfCall(kWindow) == kUnservedExitStatus);
#endif
#endif
}

#if CORE_PTR32
[[gnu::noinline]] std::uint32_t ReadThrough(const volatile std::uint32_t* p, std::uintptr_t& after)
{
    const std::uint32_t value = *p;
    after = reinterpret_cast<std::uintptr_t>(p);
    return value;
}

void CheckLowRead()
{
    constexpr std::uint32_t kLow = 0x30U;
    constexpr std::uint32_t kWord = 0x12345678U;
    std::memcpy(psx::HostPointer(psx::kRamBase + kLow), &kWord, sizeof(kWord));
    volatile std::uintptr_t low = kLow;
    std::uintptr_t after = 0;
    CHECK(ReadThrough(reinterpret_cast<const volatile std::uint32_t*>(low), after) == kWord);
    CHECK(after == kLow);
}
#endif

void CheckSnapshotGuardsAndRestore(OverlayRegistry& registry, std::span<const ProgramImage> images)
{
    CHECK(registry.CanSnapshot());
    CHECK(registry.ImageIndex(images[0]) == 0U);
    CHECK(registry.ImageIndex(images[1]) == 1U);

    registry.SetActiveExecImage(0U);
    CHECK(!registry.CanSnapshot() && registry.ActiveExecImage() == 0U);
    const std::vector<std::uint8_t> exec_chunk = registry.SerializeImagesChunk();
    std::vector<OverlayRegistry::InstalledImageRecord> parsed;
    CHECK(!registry.ValidateImagesChunk(exec_chunk, parsed));
    registry.SetActiveExecImage(std::nullopt);
    CHECK(registry.CanSnapshot());

    registry.SetPendingTransferImage(1U);
    CHECK(!registry.CanSnapshot() && registry.PendingTransferImage() == 1U);
    registry.SetPendingTransferImage(std::nullopt);
    CHECK(registry.CanSnapshot());

    registry.Activate(images[0]);
    const std::vector<std::uint8_t> valid_chunk = registry.SerializeImagesChunk();
    CHECK(registry.ValidateImagesChunk(valid_chunk, parsed));
    CHECK(parsed.size() == 1U && parsed[0].index == 0U && parsed[0].first_word == kFirstWordA);

    registry.ForgetAll();
    CHECK(registry.Installed().empty() && psx::ResolveNativeFunction(kWindow) == nullptr);
    registry.RestoreInstalledImages(parsed, false);
    CHECK(registry.IsInstalled(images[0]) && CallResolved(kWindow) == 1);
    registry.ForgetAll();
}

}

void TestProgramImages()
{
    const std::array functions_a = {
        ImageFunction{kWindow, kFunctionSize, "FirstA", reinterpret_cast<const void*>(&FirstA)},
        ImageFunction{kWindow + kFunctionSize, kFunctionSize, "SecondA",
                      reinterpret_cast<const void*>(&SecondA)},
    };
    const std::array functions_b = {
        ImageFunction{kWindow, kFunctionSize, "FirstB", reinterpret_cast<const void*>(&FirstB)},
        ImageFunction{kWindow + kFunctionSize, kFunctionSize, "SecondB",
                      NoBody(kWindow + kFunctionSize)},
    };
    const std::array images = {
        ProgramImage{"a", "", functions_a, kWindow, kFirstWordA, kWindow, kWindow + kCodeSize},
        ProgramImage{"b", "", functions_b, 0, 0, kWindow, kWindow + kCodeSize},
    };
#if CORE_PTR32
    OverlayRegistry registry(images, psx::SetExecutable);
#else
    OverlayRegistry registry(images, nullptr);
#endif
    CHECK(registry.Find(0, 0) == nullptr);
    registry.SetIdentity(1, kWindow, kFirstWordB);
#if CORE_PTR32
    CHECK(InstallCallRedirect(registry, nullptr));
#endif

    CheckFind(registry, registry.All());
    CheckFirstImage(registry, registry.All()[0]);
    CheckReplacement(registry, registry.All());
    CheckForgotten(registry, registry.All());
    CheckSnapshotGuardsAndRestore(registry, registry.All());
#if CORE_PTR32
    CheckLowRead();
#endif
}

namespace
{
namespace fs = std::filesystem;

Options Parse(std::vector<std::string> args)
{
    std::vector<char*> argv;
    argv.reserve(args.size());
    for (std::string& arg : args)
    {
        argv.push_back(arg.data());
    }
    return ParseOptions(static_cast<int>(argv.size()), argv.data());
}

void CheckBasicOptions()
{
    const Options cue = Parse({"bof3", "/discs/Breath of Fire III (USA).cue"});
    CHECK(cue.disc == "/discs/Breath of Fire III (USA).cue");

    const Options flags = Parse({"bof3", "--disc", "/tree", "--config", "/cfg/bof3.toml",
                                 "--list-missing", "--dump-vram", "90", "out.ppm", "--load-only"});
    CHECK(flags.disc == "/tree" && flags.config == "/cfg/bof3.toml");
    CHECK(flags.list_missing && flags.load_only);
    CHECK(flags.dump_after == 90 && flags.dump_path == "out.ppm");
    CHECK(flags.internal_res == 1 && !flags.internal_res_given);

    const Options scaled = Parse({"bof3", "--internal-res", "4", "--dump-vram", "90", "out.ppm"});
    CHECK(scaled.internal_res == 4 && scaled.internal_res_given);
    CHECK(Parse({"bof3", "--soak", "7"}).soak_seed == 7);

    const Game test_game{
        .title = "Test Game",
        .short_name = "TEST",
        .serial = "SLUS-00001",
        .region = "USA",
        .boot_exe = "SLUS_000.01",
        .config_name = "bof3",
    };
    const std::string plain = HelpText(false, test_game);
    CHECK(plain.starts_with("Usage: bof3 [options] [DISC]") &&
          plain.find("--headless") == std::string::npos);
    CHECK(HelpText(true, test_game).find("--headless") != std::string::npos);
    CHECK(Parse({"bof3", "-h"}).help && Parse({"bof3", "--help-all"}).help_all);
    const std::string temp_dir = fs::temp_directory_path().string();
    CHECK(Parse({"bof3", temp_dir}).disc == temp_dir);

    const Options quiet =
        Parse({"bof3", "-q", "-q", "--log-level", "debug", "--log-file", "/l.log"});
    CHECK(quiet.verbosity == -2 && quiet.log_level == "debug" && quiet.log_file == "/l.log");
    CHECK(Parse({"bof3", "--verbose", "-v"}).verbosity == 2);

    const Options none = Parse({"bof3", "notes.txt"});
    CHECK(none.disc.empty() && none.config.empty() && !none.load_only && none.dump_after == 0 &&
          none.internal_res == 0 && none.soak_seed == 0);
}

void CheckObserveOptions()
{
    const Options observed =
        Parse({"bof3", "--headless", "--seed", "3", "--frames", "600", "--until",
               "image:emi/title/game/01", "--shot", "10,20", "--vram-dump"});
    CHECK(observed.headless && observed.soak_seed == 3 && observed.frames == 600);
    CHECK(observed.until_image == "emi/title/game/01" && observed.vram_dump);
    CHECK((observed.shots == std::vector<long>{10, 20}) && observed.internal_res == 1);
    const Options diff = Parse({"bof3", "--diff", "Area_RunSetupRecord:3"});
    CHECK(diff.diff_function == "Area_RunSetupRecord" && diff.diff_nth == 3);
    CHECK(Parse({"bof3", "--diff", "Area_RunSetupRecord"}).diff_nth == 1);
    CHECK(observed.out_dir == "build/observe/run" &&
          observed.report == "build/observe/run/report.json");
}

void CheckCommandLine()
{
    CheckBasicOptions();
    CheckObserveOptions();
}

void CheckExtendedSettingsAndRebinds(const fs::path& file, const Settings& base, Keybindings& kept)
{
    Settings extended = base;
    extended.fullscreen = true;
    extended.aspect_mode = 2;
    extended.linear_filter = true;
    extended.dither_mode = 2;
    extended.vsync_mode = 1;
    extended.show_fps = true;
    extended.volume = 0.65F;
    extended.muted = true;
    extended.mute_on_focus_loss = false;
    extended.pause_on_focus_loss = true;
    extended.fast_forward_speed = 4;
    extended.fast_forward_toggle = true;
    extended.mute_fast_forward = false;
    extended.rewind_enabled = false;
    extended.rewind_buffer_mb = 128;
    CHECK(SaveSettings(file, extended));
    const Settings roundtrip = ReadSettings(file);
    CHECK(roundtrip.disc == "/discs/updated" && roundtrip.window_width == 960 &&
          roundtrip.fullscreen && roundtrip.aspect_mode == 2 && roundtrip.linear_filter &&
          roundtrip.dither_mode == 2 && roundtrip.vsync_mode == 1 && roundtrip.show_fps);
    CHECK(std::abs(roundtrip.volume - 0.65F) < 0.01F && roundtrip.muted &&
          !roundtrip.mute_on_focus_loss && roundtrip.pause_on_focus_loss);
    CHECK(roundtrip.fast_forward_speed == 4 && roundtrip.fast_forward_toggle &&
          !roundtrip.mute_fast_forward && !roundtrip.rewind_enabled &&
          roundtrip.rewind_buffer_mb == 128);

    kept.keys[static_cast<std::size_t>(InputAction::FastForward)] = {"LShift"};
    kept.pad[static_cast<std::size_t>(InputAction::QuickSave)] = {"guide+north"};
    kept.sticks.left_deadzone = 0.30F;
    CHECK(SaveKeybindingsFile(file, kept));
    Keybindings reloaded_kb;
    std::string error;
    CHECK(LoadKeybindingsFile(file, reloaded_kb, error));
    CHECK(reloaded_kb.keys[static_cast<std::size_t>(InputAction::FastForward)] ==
          std::vector<std::string>{"LShift"});
    CHECK(reloaded_kb.pad[static_cast<std::size_t>(InputAction::QuickSave)] ==
          std::vector<std::string>{"guide+north"});
    CHECK(std::abs(reloaded_kb.sticks.left_deadzone - 0.30F) < 0.01F);
    CHECK(ReadSettings(file).disc == "/discs/updated");
}

void CheckSettingsFile()
{
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const fs::path folder = fs::temp_directory_path() / ("bof3-options-" + std::to_string(stamp));
    fs::create_directories(folder);

    std::ofstream(folder / "good.toml") << "[disc]\npath = \"/games/bof3\"\n"
                                        << "[video]\ninternal_res = 2\n"
                                        << "[window]\nwidth = 960\nheight = 720\n"
                                        << "[log]\nlevel = \"warn\"\n"
                                        << "[input.keys]\ncross = \"J\"\n";
    const Settings good = ReadSettings(folder / "good.toml");
    CHECK(good.disc == "/games/bof3" && good.internal_res == 2);
    CHECK(good.window_width == 960 && good.window_height == 720 && good.log_level == "warn");
    CHECK(ReadSettings(folder / "absent.toml").disc.empty());
    CHECK(ReadSettings({}).disc.empty());

    std::ofstream(folder / "bad.toml") << "[disc]\npath = \n";
    CHECK(ReadSettings(folder / "bad.toml").disc.empty());

    const fs::path cached = folder / "cached.toml";
    CHECK(SaveDiscSetting(cached, "/discs/bof3"));
    CHECK(!fs::exists(fs::path(cached.string() + ".tmp")));
    CHECK(ReadSettings(cached).disc == "/discs/bof3");
    CHECK(SaveWindowSize(cached, 800, 600));
    CHECK(!fs::exists(fs::path(cached.string() + ".tmp")));
    const Settings resized = ReadSettings(cached);
    CHECK(resized.disc == "/discs/bof3" && resized.window_width == 800 &&
          resized.window_height == 600);
    CHECK(SaveDiscSetting(folder / "good.toml", "/discs/updated"));
    const Settings updated = ReadSettings(folder / "good.toml");
    CHECK(updated.disc == "/discs/updated" && updated.internal_res == 2 &&
          updated.window_width == 960 && updated.window_height == 720);
    Keybindings kept;
    std::string error;
    CHECK(LoadKeybindingsFile(folder / "good.toml", kept, error));
    CHECK(kept.keys[static_cast<std::size_t>(PadButton::Cross)] == std::vector<std::string>{"J"});
    CheckExtendedSettingsAndRebinds(folder / "good.toml", updated, kept);
    fs::remove_all(folder);
}

void CheckRewindScrub()
{
    psx::RewindBuffer rewind(
        psx::RewindConfig{.max_memory_bytes = 65536U, .keyframe_interval = 4U});
    std::vector<std::uint8_t> state(64U, 0U);
    for (std::uint64_t i = 0; i < 6U; ++i)
    {
        state[0] = static_cast<std::uint8_t>(i + 1U);
        CHECK(rewind.Push(i * 15U, state));
    }
    std::uint64_t vs = 0;
    std::vector<std::uint8_t> out_state;
    CHECK(rewind.PeekAt(2U, vs, out_state) && vs == 30U && out_state[0] == 3U);
    CHECK(rewind.PeekAt(5U, vs, out_state) && vs == 75U && out_state[0] == 6U);
    rewind.TruncateTo(3U);
    CHECK(rewind.Size() == 3U && rewind.VSyncAt(2U) == 30U);
}

void CheckCorruptSaveSlot(const fs::path& slot1)
{
    std::vector<std::uint8_t> raw;
    {
        std::ifstream in(slot1, std::ios::binary);
        raw.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }
    raw.back() ^= 0x5AU;
    {
        std::ofstream out(slot1, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(raw.data()),
                  static_cast<std::streamsize>(raw.size()));
    }
    psx::SnapshotArchive loaded;
    std::string err;
    const SaveSlotSummary corrupt = InspectSaveSlotFile(slot1, 1);
    CHECK(corrupt.occupied && corrupt.corrupted);
    CHECK(ReadSaveSlotArchive(slot1, loaded, err) == psx::SnapshotError::CrcMismatch);
    CHECK(DeleteSaveSlotFile(slot1));
    CHECK(!InspectSaveSlotFile(slot1, 1).occupied);
}

void CheckSaveStateSlotsAndRewind()
{
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const fs::path folder = fs::temp_directory_path() / ("bof3-states-" + std::to_string(stamp));
    fs::create_directories(folder);

    const fs::path slot1 = SaveStatePath(folder, 1);
    CHECK(!InspectSaveSlotFile(slot1, 1).occupied);

    const std::array<std::uint8_t, 12> src_rgb = {
        255, 0, 0, 0, 255, 0, 0, 0, 255, 255, 255, 0,
    };
    const std::vector<std::uint8_t> thumb = DownscaleRgb24(src_rgb, 2, 2, 2, 2);
    CHECK(thumb.size() == 12U);

    std::vector<std::uint8_t> meta(32U + thumb.size(), 0U);
    core::WriteInt<std::uint32_t, false>(meta.data() + 12U, 420U);
    core::WriteInt<std::uint64_t, false>(meta.data() + 16U, 1700000000ULL);
    core::WriteInt<std::uint32_t, false>(meta.data() + 24U, 2U);
    core::WriteInt<std::uint32_t, false>(meta.data() + 28U, 2U);
    std::memcpy(meta.data() + 32U, thumb.data(), thumb.size());

    psx::SnapshotArchive archive(999U);
    CHECK(archive.AddChunk(psx::kChunkMeta, meta) == psx::SnapshotError::Ok);
    std::string err;
    CHECK(WriteSaveSlotArchive(slot1, archive, err) == psx::SnapshotError::Ok);

    const SaveSlotSummary summary = InspectSaveSlotFile(slot1, 1);
    CHECK(summary.occupied && !summary.corrupted && summary.frame == 420U &&
          summary.timestamp_sec == 1700000000LL && summary.thumb_w == 2U && summary.thumb_h == 2U &&
          summary.thumb_rgb == thumb);

    psx::SnapshotArchive loaded;
    CHECK(ReadSaveSlotArchive(slot1, loaded, err) == psx::SnapshotError::Ok);
    CHECK(loaded.Header().vsync_count == 999U);
    CheckCorruptSaveSlot(slot1);
    fs::remove_all(folder);
    CheckRewindScrub();
}

std::vector<std::string> ReadLines(const fs::path& file, std::size_t mask)
{
    std::ifstream in(file);
    std::vector<std::string> lines;
    for (std::string line; std::getline(in, line);)
    {
        lines.push_back(line.substr(mask));
    }
    return lines;
}

void CheckLog()
{
    constexpr std::size_t kStamp = std::string_view("12:04:07.312  ").size();
    CHECK(core::Log::ParseLevel("warn") == core::Log::Level::Warn &&
          !core::Log::ParseLevel("loud"));
    CHECK(core::Log::Shift(core::Log::Level::Info, 1) == core::Log::Level::Debug);
    CHECK(core::Log::Shift(core::Log::Level::Info, -1) == core::Log::Level::Warn);
    CHECK(core::Log::Shift(core::Log::Level::Error, -5) == core::Log::Level::Error);

    const fs::path dir = fs::temp_directory_path() / "bof3_log_test";
    fs::remove_all(dir);
    const fs::path file = dir / "bof3.log";
    core::Log::SetStderr(false);
    core::Log::SetLevel(core::Log::Level::Info);
    CHECK(core::Log::Open(file));
    core::Log::Info("disc", "disc image \"{}\" (serial {})", "a.cue", "SLUS-00422");
    core::Log::Debug("game", "hidden");
    core::Log::Warn("audio", "device lost, reopening \"{}\"", "Speakers");
    core::Log::Info("game", "ready in {} ms", 812);
    const std::size_t ready = ReadLines(file, kStamp).size();
    for (int frame = 0; frame < 600; ++frame)
    {
        core::Log::Debug("game", "frame {}", frame);
    }
    CHECK(ReadLines(file, kStamp).size() == ready);
    for (int i = 0; i < 3; ++i)
    {
        core::Log::Warn("input", "pad lost");
    }
    core::Log::Error("game", "stopped");
    core::Log::Close();
    const std::vector<std::string> want = {
        "INFO  disc    disc image \"a.cue\" (serial SLUS-00422)",
        "WARN  audio   device lost, reopening \"Speakers\"",
        "INFO  game    ready in 812 ms",
        "WARN  input   pad lost",
        "WARN  input   last message repeated 2 times",
        "ERROR game    stopped",
    };
    CHECK(ReadLines(file, kStamp) == want);

    CHECK(core::Log::Open(file));
    core::Log::Info("game", "second run");
    core::Log::Close();
    CHECK(ReadLines(file, kStamp) == std::vector<std::string>{"INFO  game    second run"});
    CHECK(ReadLines(dir / "bof3.previous.log", kStamp) == want);
    fs::remove_all(dir);
    core::Log::SetStderr(true);
}

void CheckDiscSentence()
{
    CHECK(SerialInSystemCnf("BOOT = cdrom:\\SLUS_004.22;1\r\nTCB = 4\r\n") == "SLUS-00422");
    CHECK(SerialInSystemCnf("BOOT = cdrom:\\SCES_012.34;1") == "SCES-01234");
    CHECK(!SerialInSystemCnf("BOOT = cdrom:\\GAME.EXE;1"));
    const Game test_game{
        .title = "Test Game",
        .short_name = "TEST",
        .serial = "SLUS-00422",
        .region = "USA",
        .boot_exe = "SLUS_004.22",
        .config_name = "test",
    };
    const std::optional<std::string> other = "SLES-02834";
    const std::string wrong = WrongDiscSentence(other, test_game, "x");
    CHECK(wrong.find("SLES-02834") != std::string::npos &&
          wrong.find("SLUS-00422") != std::string::npos);
    CHECK(WrongDiscSentence(std::nullopt, test_game, "x")
              .starts_with("This is not a PlayStation disc"));
    CHECK(WrongDiscSentence("SLUS-00422", test_game, "BIN/A.EMI is missing")
              .find("BIN/A.EMI is missing") != std::string::npos);
}

void CheckSearchOrder()
{
    Options options;
    options.disc = "/arg";
    const Settings settings{.disc = "/configured", .internal_res = 3};
    const std::vector<fs::path> want = {"/arg", "/exe", "/cwd", "/configured"};
    CHECK(DiscCandidates(options, settings, "/exe", "/cwd") == want);

    CHECK(EffectiveInternalRes(options, settings) == 3);

    options.dump_after = 60;
    CHECK(EffectiveInternalRes(options, settings) == 1);
    options.internal_res = 4;
    options.internal_res_given = true;
    CHECK(EffectiveInternalRes(options, settings) == 4);
}

void CheckKeybindings()
{
    const Keybindings defaults = DefaultKeybindings();
    CHECK(defaults.keys[static_cast<std::size_t>(PadButton::Cross)] ==
          std::vector<std::string>{"Z"});
    CHECK(defaults.keys[static_cast<std::size_t>(PadButton::Start)] ==
          std::vector<std::string>{"Return"});
    CHECK(defaults.pad[static_cast<std::size_t>(PadButton::Cross)] ==
          std::vector<std::string>{"south"});
    CHECK(defaults.pad[static_cast<std::size_t>(InputAction::Menu)] ==
          (std::vector<std::string>{"guide", "left_stick+right_stick"}));

    Keybindings custom;
    std::string error;
    CHECK(ParseKeybindings("[input]\nleft_deadzone = 0.4\nleft_diagonal = 0.5\n"
                           "right_deadzone = 0.45\ntrigger_threshold = 0.6\n"
                           "[input.keys]\ncross = [\"Space\", \"J\"]\nstart = \"Enter\"\nl3 = []\n"
                           "[input.pad]\ncross = \"east\"\nhelp = \"guide+north\"\n",
                           custom, error));
    CHECK(custom.keys[static_cast<std::size_t>(PadButton::Cross)] ==
          (std::vector<std::string>{"Space", "J"}));
    CHECK(custom.keys[static_cast<std::size_t>(PadButton::Start)] ==
          std::vector<std::string>{"Enter"});
    CHECK(custom.keys[static_cast<std::size_t>(PadButton::L3)].empty());
    CHECK(custom.pad[static_cast<std::size_t>(PadButton::Cross)] ==
          std::vector<std::string>{"east"});
    CHECK(std::abs(custom.sticks.left_deadzone - 0.4F) < 0.001F &&
          std::abs(custom.sticks.left_diagonal - 0.5F) < 0.001F);
    CHECK(std::abs(custom.sticks.right_deadzone - 0.45F) < 0.001F &&
          std::abs(custom.sticks.trigger_threshold - 0.6F) < 0.001F);

    CHECK(ParseKeybindings("[disc]\npath = \"/d\"\n", custom, error));
    CHECK(custom.keys == defaults.keys && custom.pad == defaults.pad &&
          custom.sticks == defaults.sticks);
    CHECK(!ParseKeybindings("[input.keys]\nturbo = \"T\"\n", custom, error));
    CHECK(!ParseKeybindings("[input.keys]\ncross = 4\n", custom, error));
    CHECK(!ParseKeybindings("[input.pad]\ncross = \"bogus\"\n", custom, error));
    CHECK(!ParseKeybindings("[input]\nleft_deadzone = 2.0\n", custom, error));
    CHECK(!ParseKeybindings("[input.keys\n", custom, error));
    CHECK(LoadKeybindingsFile("/nonexistent/bof3.toml", custom, error));
    CHECK(custom.keys == defaults.keys);
}

std::uint16_t Ps1Bit(PadButton button)
{
    const auto raw = static_cast<std::uint16_t>(1U << static_cast<std::size_t>(button));
    return static_cast<std::uint16_t>((raw >> 8U) | (raw << 8U));
}

void CheckStickAndTriggerRouting()
{
    InputRouter router;
    PadDeviceState pad;
    pad.left_x = 0.20F;
    CHECK(router.Update(0, pad).game_pad == 0);

    pad.left_x = 0.90F;
    pad.left_y = 0.10F;
    CHECK(router.Update(0, pad).game_pad == Ps1Bit(PadButton::Right));

    pad.left_x = 0.70F;
    pad.left_y = -0.70F;
    CHECK(router.Update(0, pad).game_pad == (Ps1Bit(PadButton::Right) | Ps1Bit(PadButton::Up)));

    pad = PadDeviceState{};
    pad.right_x = -0.80F;
    CHECK(router.Update(0, pad).game_pad == Ps1Bit(PadButton::L1));
    pad.right_x = 0.80F;
    CHECK(router.Update(0, pad).game_pad == Ps1Bit(PadButton::R1));

    pad = PadDeviceState{};
    pad.left_trigger = 0.50F;
    pad.right_trigger = 0.10F;
    CHECK(router.Update(0, pad).game_pad == Ps1Bit(PadButton::L2));
}

void CheckChordsAndLayers()
{
    InputRouter router;
    PadDeviceState pad;
    pad.buttons[static_cast<std::size_t>(PadToken::Guide)] = true;
    pad.buttons[static_cast<std::size_t>(PadToken::Start)] = true;
    const RouterOutput help = router.Update(0, pad);
    CHECK((help.shell_triggers & (1U << static_cast<std::size_t>(InputAction::Help))) != 0U);
    CHECK((help.game_pad & Ps1Bit(PadButton::Start)) == 0U);

    CHECK(router.Update(0, PadDeviceState{}).game_pad == 0U);
    pad = PadDeviceState{};
    pad.buttons[static_cast<std::size_t>(PadToken::LeftStick)] = true;
    pad.buttons[static_cast<std::size_t>(PadToken::RightStick)] = true;
    const RouterOutput menu = router.Update(0, pad);
    CHECK((menu.shell_triggers & (1U << static_cast<std::size_t>(InputAction::Menu))) != 0U);
    CHECK(menu.game_pad == 0U);

    pad = PadDeviceState{};
    pad.buttons[static_cast<std::size_t>(PadToken::RightStick)] = true;
    pad.right_x = 0.90F;
    const RouterOutput radial = router.Update(0, pad);
    CHECK(radial.radial_held && (radial.game_pad & Ps1Bit(PadButton::R1)) == 0U);

    router.SetLayer(InputLayer::Overlay);
    pad = PadDeviceState{};
    pad.buttons[static_cast<std::size_t>(PadToken::South)] = true;
    const RouterOutput overlay = router.Update(0, pad);
    CHECK(overlay.game_pad == 0U &&
          (overlay.overlay_actions & (1U << static_cast<std::size_t>(PadButton::Cross))) != 0U);

    router.SetLayer(InputLayer::Game);
    CHECK(router.Update(0, pad).game_pad == 0U);
    CHECK(router.Update(0, PadDeviceState{}).game_pad == 0U);
    CHECK(router.Update(0, pad).game_pad == Ps1Bit(PadButton::Cross));
}

void CheckRouteClockAndNeutrality()
{
    InputScript vsync_script;
    std::string error;
    CHECK(ParseInputScript("# comment\n0008@100-104 4000@200-204\n", vsync_script, error));
    CHECK(vsync_script.clock == RouteClock::VSync);
    CHECK(SampleInputScript(vsync_script, 50, 100) == 0x0008U);
    CHECK(SampleInputScript(vsync_script, 100, 200) == 0x4000U);

    InputScript frame_script;
    CHECK(ParseInputScript("# clock: frames\n0008@100-104\n", frame_script, error));
    CHECK(frame_script.clock == RouteClock::Frames);
    CHECK(SampleInputScript(frame_script, 100, 200) == 0x0008U);
    CHECK(SampleInputScript(frame_script, 50, 100) == 0U);
    CHECK(!ParseInputScript("not_a_press\n", frame_script, error));
    CHECK(!ParseInputScript("0008@100-104xyz\n", frame_script, error));
    CHECK(!ParseInputScript("10000@100-104\n", frame_script, error));

    for (const InputSettingSpec& spec : InputSettingsRegistry())
    {
        CHECK(spec.kind == SettingClass::Comfort);
    }
}

void CheckControlsDocMatchesRegistry()
{
    const fs::path doc =
        fs::path(__FILE__).parent_path().parent_path().parent_path() / "docs" / "settings.md";
    std::ifstream in(doc);
    CHECK(static_cast<bool>(in));
    const std::string content{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    constexpr std::string_view kBegin = "<!-- BEGIN GENERATED:controls -->\n\n";
    constexpr std::string_view kEnd = "\n<!-- END GENERATED:controls -->";
    const auto start = content.find(kBegin);
    const auto stop = content.find(kEnd);
    CHECK(start != std::string::npos && stop != std::string::npos && stop > start);
    if (start != std::string::npos && stop != std::string::npos && stop > start)
    {
        const std::string_view actual =
            std::string_view(content).substr(start + kBegin.size(), stop - (start + kBegin.size()));
        const std::string expected = FormatControlsMarkdown();
        CHECK(actual == expected);
    }
}

}

void TestOptions()
{
    CheckCommandLine();
    CheckSettingsFile();
    CheckSearchOrder();
    CheckKeybindings();
    CheckStickAndTriggerRouting();
    CheckChordsAndLayers();
    CheckRouteClockAndNeutrality();
    CheckControlsDocMatchesRegistry();
    CheckLog();
    CheckDiscSentence();
    CheckSaveStateSlotsAndRewind();
}

}

int main()
{
#if CORE_PTR32
    if (!psx::MapFixed(psx::kRamBase, psx::kRamSize, "main RAM"))
    {
        return 1;
    }
#endif

    engine::test::TestPsxExe();
    engine::test::TestProgramImages();
    engine::test::TestOptions();

    if (engine::test::g_failures != 0)
    {
        return 1;
    }
    std::printf("core tests: all passed\n");
    return 0;
}
