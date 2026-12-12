#include "psx/address_space.h"
#include "psx/cd.h"
#include "psx/disc.h"
#include "psx/pad_bits.h"
#include "psx/snapshot.h"

#include "core/clock.h"
#include "core/hash.h"
#include "core/log.h"
#include "core/rewind.h"
#include "engine/audio_out.h"
#include "engine/cheats.h"
#include "engine/crash.h"
#include "engine/features.h"
#include "engine/keybindings.h"
#include "engine/metrics.h"
#include "engine/options.h"
#include "engine/overlay.h"
#include "engine/saves.h"
#include "engine/settings_table.h"
#include "frontend/digest_log.h"
#include "frontend/video_sdl3.h"
#include "machine/game.h"
#include "machine/images.h"
#include "machine/overlay_registry.h"
#ifdef BOF3_WITH_SIM
#include "sim/setup.h"
#endif

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <ios>
#include <iterator>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#ifndef _WIN32
#include <csignal>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif
#if defined(__GLIBC__)
#include <malloc.h>
#endif

// NOLINTNEXTLINE(readability-identifier-naming)
extern "C" [[noreturn]] void bof3_unbound_call(std::uint32_t address, const char* name);

#define CHECK(expr) ::engine::test::Check((expr), #expr, __FILE__, __LINE__)

namespace engine::test
{
namespace
{
int g_failures = 0;

void Check(bool ok, const char* what, const char* file, int line)
{
    if (ok)
    {
        return;
    }
    std::fprintf(stderr, "%s:%d: FAILED: %s\n", file, line, what);
    ++g_failures;
}
} // namespace

void TestPsxExe();
void TestProgramImages();
void TestOptions();
int RunInputHotplugTest();

namespace
{
constexpr std::uint32_t kWindow = 0x80100000U;
constexpr std::uint32_t kBossHookAddr = 0x800C18FCU;
constexpr std::uint32_t kFunctionSize = 16;

const void* s_slot_first = nullptr;
const void* s_slot_second = nullptr;
const void* s_slot_boss_hook = nullptr;
} // namespace

const void* NoBody(std::uint32_t address)
{
    return reinterpret_cast<const void*>(static_cast<std::uintptr_t>(address));
}

int CallSlot(const void* slot)
{
    return slot != nullptr ? reinterpret_cast<int (*)()>(const_cast<void*>(slot))() : -1;
}

namespace
{
constexpr std::uint32_t kTable = 0x80120000U;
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

void CheckFind(const machine::OverlayRegistry& registry,
               std::span<const machine::ProgramImage> images)
{
    CHECK(registry.Find(kWindow, kFirstWordA) == images.data());
    CHECK(registry.Find(kWindow, kFirstWordB) == &images[1]);
    CHECK(registry.Find(kWindow, 0) == nullptr);
    CHECK(registry.Find(kWindow, kAssetWord) == nullptr);
    CHECK(registry.Find(kWindow + kFunctionSize, kFirstWordA) == nullptr);
    CHECK(registry.Named("b") == &images[1] && registry.Named("c") == nullptr);
}

void CheckFirstImage(machine::OverlayRegistry& registry, const machine::ProgramImage& image)
{
    registry.Activate(image);
    CHECK(registry.IsInstalled(image));
    CHECK(CallSlot(s_slot_first) == 1);

    const std::uint32_t second = kWindow + kFunctionSize;
    std::memcpy(psx::HostPointer(kTable), &second, sizeof(second));
    std::uint32_t pointer = 0;
    std::memcpy(&pointer, psx::HostPointer(kTable), sizeof(pointer));
    CHECK(pointer == second && CallSlot(s_slot_second) == 2);
}

void CheckReplacement(machine::OverlayRegistry& registry,
                      std::span<const machine::ProgramImage> images)
{
    registry.ForgetOverlapping(kWindow + kCodeSize, kWindow + (2 * kCodeSize));
    CHECK(registry.IsInstalled(images[0]));

    registry.ForgetOverlapping(kWindow + kCodeSize - 1, kWindow + kCodeSize);
    CHECK(!registry.IsInstalled(images[0]));
    CHECK(s_slot_first == nullptr && s_slot_second == nullptr);
    registry.Activate(images[1]);
    CHECK(registry.IsInstalled(images[1]));
    CHECK(CallSlot(s_slot_first) == 3);
    CHECK(s_slot_second == nullptr);
    CHECK(registry.MissingBodies().size() == 1);
}

void CheckForgotten(machine::OverlayRegistry& registry,
                    std::span<const machine::ProgramImage> images)
{
    registry.ForgetOverlapping(kWindow, kWindow + 1);
    CHECK(!registry.IsInstalled(images[0]) && !registry.IsInstalled(images[1]));
    CHECK(s_slot_first == nullptr && s_slot_second == nullptr);
}

void CheckSnapshotGuardsAndRestore(machine::OverlayRegistry& registry,
                                   std::span<const machine::ProgramImage> images)
{
    CHECK(registry.CanSnapshot());
    CHECK(registry.ImageIndex(images[0]) == 0U);
    CHECK(registry.ImageIndex(images[1]) == 1U);

    registry.SetActiveExecImage(0U);
    CHECK(!registry.CanSnapshot() && registry.ActiveExecImage() == 0U);
    const std::vector<std::uint8_t> exec_chunk = registry.SerializeImagesChunk();
    std::vector<machine::OverlayRegistry::InstalledImageRecord> parsed;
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
    CHECK(registry.Installed().empty() && s_slot_first == nullptr && s_slot_second == nullptr);
    registry.RestoreInstalledImages(parsed);
    CHECK(registry.IsInstalled(images[0]) && CallSlot(s_slot_first) == 1 &&
          CallSlot(s_slot_second) == 2);
    registry.ForgetAll();
    CHECK(s_slot_first == nullptr && s_slot_second == nullptr);
}

void CheckUnboundAbort()
{
#ifndef _WIN32
    std::array<int, 2> fds{-1, -1};
    CHECK(::pipe(fds.data()) == 0);
    const pid_t child = ::fork();
    CHECK(child >= 0);
    if (child == 0)
    {
        ::close(fds[0]);
        ::dup2(fds[1], STDERR_FILENO);
        ::close(fds[1]);
        bof3_unbound_call(kBossHookAddr, "func_800C18FC");
    }
    ::close(fds[1]);
    std::string child_err;
    std::array<char, 256> buf{};
    for (ssize_t n = 0; (n = ::read(fds[0], buf.data(), buf.size())) > 0;)
    {
        child_err.append(buf.data(), static_cast<std::size_t>(n));
    }
    ::close(fds[0]);
    int status = 0;
    CHECK(::waitpid(child, &status, 0) == child);
    CHECK(WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT); // NOLINT(misc-include-cleaner)
    CHECK(child_err.find("0x800C18FC") != std::string::npos);
    CHECK(child_err.find("func_800C18FC") != std::string::npos);
    CHECK(child_err.find("emi/battle/battle/03") != std::string::npos);
#endif
}

void CheckBossImportSlotSwitch(machine::OverlayRegistry& registry,
                               std::span<const machine::ProgramImage> images)
{
    registry.Activate(images[0]);
    registry.Activate(images[1]);
    CHECK(s_slot_boss_hook == reinterpret_cast<const void*>(&SecondA));
    CHECK(CallSlot(s_slot_boss_hook) == 2);

    const std::string loaded_msg =
        machine::FormatUnboundCall(&registry, kBossHookAddr, "func_800C18FC");
    CHECK(loaded_msg.find("0x800C18FC") != std::string::npos);
    CHECK(loaded_msg.find("emi/battle/battle/03") != std::string::npos);
    CHECK(loaded_msg.find("emi/boss/boss004/13") != std::string::npos);

    registry.ForgetOverlapping(kBossHookAddr, kBossHookAddr + kCodeSize);
    CHECK(s_slot_boss_hook == nullptr);

    CheckUnboundAbort();

    registry.Activate(images[2]);
    CHECK(CallSlot(s_slot_boss_hook) == 3);
    registry.ForgetAll();
    CHECK(s_slot_boss_hook == nullptr);
}

machine::ProgramImage MakeBossImage(const char* name, std::span<const machine::ImageFunction> fns,
                                    std::uint32_t addr, std::uint32_t word)
{
    return machine::ProgramImage{name, "", fns, {}, {}, addr, word, addr, addr + kCodeSize};
}

void CheckBossImportSlotAndUnboundCall()
{
    s_slot_boss_hook = nullptr;
    const std::array battle_fns = {
        machine::ImageFunction{kTable, kFunctionSize, "BattleStep",
                               reinterpret_cast<const void*>(&FirstA)},
    };
    const std::array boss_a_fns = {
        machine::ImageFunction{kBossHookAddr, kFunctionSize, "BossA",
                               reinterpret_cast<const void*>(&SecondA), nullptr, &s_slot_boss_hook},
    };
    const std::array boss_b_fns = {
        machine::ImageFunction{kBossHookAddr, kFunctionSize, "BossB",
                               reinterpret_cast<const void*>(&FirstB), nullptr, &s_slot_boss_hook},
    };
    const std::array images = {
        MakeBossImage("emi/battle/battle/03", battle_fns, kTable, kFirstWordA),
        MakeBossImage("emi/boss/boss004/13", boss_a_fns, kBossHookAddr, kFirstWordB),
        MakeBossImage("emi/boss/boss013/16", boss_b_fns, kBossHookAddr, kAssetWord),
    };
    machine::OverlayRegistry registry(images);
    CHECK(machine::OverlayRegistry::Active() == &registry);
    CHECK(s_slot_boss_hook == nullptr);

    const std::string empty_msg =
        machine::FormatUnboundCall(&registry, kBossHookAddr, "func_800C18FC");
    CHECK(empty_msg.find("0x800C18FC") != std::string::npos);
    CHECK(empty_msg.find("func_800C18FC") != std::string::npos);
    CHECK(empty_msg.find("none") != std::string::npos);

    CheckBossImportSlotSwitch(registry, registry.All());
}

void CheckMutableStateResetAndSnapshotPreserve()
{
    std::array<std::uint8_t, 4> mut_state{0xAAU, 0xBBU, 0xCCU, 0xDDU};
    const std::array mut_regions = {
        machine::StateRegion{mut_state.data(), mut_state.size()},
    };
    const std::array fns = {
        machine::ImageFunction{kWindow, kFunctionSize, "FirstA",
                               reinterpret_cast<const void*>(&FirstA)},
    };
    const std::array images = {
        machine::ProgramImage{
            "mut", "", fns, {}, mut_regions, kWindow, kFirstWordA, kWindow, kWindow + kCodeSize},
    };
    machine::OverlayRegistry registry(images);
    registry.Activate(registry.All()[0], true);
    mut_state = {0x11U, 0x22U, 0x33U, 0x44U};
    const std::vector<std::uint8_t> chunk = registry.SerializeImagesChunk();
    std::vector<machine::OverlayRegistry::InstalledImageRecord> parsed;
    CHECK(registry.ValidateImagesChunk(chunk, parsed));

    registry.RestoreInstalledImages(parsed);
    CHECK((mut_state == std::array<std::uint8_t, 4>{0x11U, 0x22U, 0x33U, 0x44U}));

    registry.ForgetAll();
    registry.Activate(registry.All()[0], true);
    CHECK((mut_state == std::array<std::uint8_t, 4>{0xAAU, 0xBBU, 0xCCU, 0xDDU}));
}

void CheckDataOnlyOverlay()
{
    std::array<std::uint8_t, 16> slot{};
    const std::array<std::uint8_t, 16> payload_a = {1, 2, 3, 4, 5, 6, 7, 8};
    const std::array<std::uint8_t, 16> payload_b = {9, 8, 7, 6, 5, 4, 3, 2};
    const std::array binds_a = {
        machine::OverlayDataBinding{slot.data(), payload_a.data(), payload_a.size()},
    };
    const std::array binds_b = {
        machine::OverlayDataBinding{slot.data(), payload_b.data(), payload_b.size()},
    };
    const std::array images = {
        machine::ProgramImage{"data_a", "", {}, binds_a, {}, kWindow, kFirstWordA, 0, 0},
        machine::ProgramImage{"data_b", "", {}, binds_b, {}, kWindow, kFirstWordB, 0, 0},
    };
    machine::OverlayRegistry registry(images);
    CHECK(registry.Find(kWindow, kFirstWordA) == registry.All().data());
    CHECK(registry.Find(kWindow, kFirstWordB) == &registry.All()[1]);

    registry.Activate(registry.All()[0]);
    CHECK(registry.IsInstalled(registry.All()[0]));
    CHECK(slot == payload_a);

    registry.ForgetOverlapping(kWindow + kCodeSize, kWindow + (2 * kCodeSize));
    CHECK(registry.IsInstalled(registry.All()[0]));

    registry.ForgetOverlapping(kWindow, kWindow + kCodeSize);
    CHECK(!registry.IsInstalled(registry.All()[0]));

    registry.Activate(registry.All()[1]);
    CHECK(registry.IsInstalled(registry.All()[1]));
    CHECK(slot == payload_b);
}

} // namespace

void TestProgramImages()
{
    s_slot_first = nullptr;
    s_slot_second = nullptr;
    const std::array functions_a = {
        machine::ImageFunction{kWindow, kFunctionSize, "FirstA",
                               reinterpret_cast<const void*>(&FirstA), nullptr, &s_slot_first},
        machine::ImageFunction{kWindow + kFunctionSize, kFunctionSize, "SecondA",
                               reinterpret_cast<const void*>(&SecondA), nullptr, &s_slot_second},
    };
    const std::array functions_b = {
        machine::ImageFunction{kWindow, kFunctionSize, "FirstB",
                               reinterpret_cast<const void*>(&FirstB), nullptr, &s_slot_first},
        machine::ImageFunction{kWindow + kFunctionSize, kFunctionSize, "SecondB", nullptr, nullptr,
                               &s_slot_second},
    };
    const std::array images = {
        machine::ProgramImage{
            "a", "", functions_a, {}, {}, kWindow, kFirstWordA, kWindow, kWindow + kCodeSize},
        machine::ProgramImage{"b", "", functions_b, {}, {}, 0, 0, kWindow, kWindow + kCodeSize},
    };
    machine::OverlayRegistry registry(images);
    CHECK(registry.Find(0, 0) == nullptr);
    registry.SetIdentity(1, kWindow, kFirstWordB);

    CheckFind(registry, registry.All());
    CheckFirstImage(registry, registry.All()[0]);
    CheckReplacement(registry, registry.All());
    CheckForgotten(registry, registry.All());
    CheckSnapshotGuardsAndRestore(registry, registry.All());
    CheckDataOnlyOverlay();
    CheckBossImportSlotAndUnboundCall();
    CheckMutableStateResetAndSnapshotPreserve();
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
    CHECK(flags.dump_at.size() == 1 && flags.dump_at[0].offset == 90 &&
          flags.dump_path == "out.ppm");
    CHECK(flags.internal_res == 1 && !flags.internal_res_given);

#if BOF3_FEATURE_VIDEO_FILTERS
    const Options scaled = Parse({"bof3", "--internal-res", "4", "--dump-vram", "90", "out.ppm"});
    CHECK(scaled.internal_res == 4 && scaled.internal_res_given);
#else
    CHECK(!Parse({"bof3", "--internal-res", "4"}).parse_error.empty());
#endif
    CHECK(Parse({"bof3", "--seed", "7"}).soak_seed == 7);

    const machine::Game test_game{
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

    const Options quiet = Parse({"bof3", "-q", "-q", "--log-level", "debug", "--log-channel",
                                 "cd=debug,spu=off", "--log-file", "/l.log"});
    CHECK(quiet.verbosity == -2 && quiet.log_level == "debug" &&
          quiet.log_channels == "cd=debug,spu=off" && quiet.log_file == "/l.log");
    CHECK(Parse({"bof3", "--verbose", "-v"}).verbosity == 2);

    const Options none = Parse({"bof3", "notes.txt"});
    CHECK(none.disc.empty() && none.config.empty() && !none.load_only && none.dump_at.empty() &&
          none.internal_res == 0 && none.soak_seed == 0);
}

void CheckObserveOptions()
{
    const Options observed =
        Parse({"bof3", "--headless", "--seed", "3", "--frames", "600", "--until",
               "image:emi/title/game/01", "--shot", "10,image:emi/title/game/01+20", "--vram-dump",
#if BOF3_FEATURE_FAST_CD_LOAD
               "--fast-cd-load",
#endif
               "--vanilla"});
    CHECK(observed.headless && observed.soak_seed == 3 && observed.frames == 600);
    CHECK(observed.until_image == "emi/title/game/01" && observed.vram_dump && observed.vanilla);
#if BOF3_FEATURE_FAST_CD_LOAD
    CHECK(observed.fast_cd_load);
#else
    CHECK(!Parse({"bof3", "--fast-cd-load"}).parse_error.empty());
#endif
    CHECK(observed.shots.size() == 2 && observed.shots[0].event.empty() &&
          observed.shots[0].offset == 10 && observed.shots[1].event == "image:emi/title/game/01" &&
          observed.shots[1].offset == 20 && observed.internal_res == 1);
    CHECK(observed.out_dir == "build/observe/run" &&
          observed.report == "build/observe/run/report.json");
    CHECK(Parse({"bof3", "--mute-audio"}).mute_audio);
    CHECK(Parse({"bof3", "--mute-audio=false"}).mute_audio == false);
    const Options sim = Parse({"bof3", "--load-snapshot", "a.bin", "--save-snapshot", "b.bin",
                               "--sim-setup", "case.toml"});
    CHECK(sim.load_snapshot == "a.bin" && sim.save_snapshot == "b.bin" &&
          sim.sim_setup == "case.toml");
    CHECK(!Parse({"bof3"}).fast_cd_load);
}

void CheckSwitchErrorsAndSaveFlags()
{
    CHECK(Parse({"bof3", "-V"}).version && Parse({"bof3", "--version"}).version);
#if BOF3_FEATURE_VIDEO_FILTERS
    CHECK(Parse({"bof3", "--internal-res=4"}).internal_res == 4);
#else
    CHECK(!Parse({"bof3", "--internal-res=4"}).parse_error.empty());
#endif
    CHECK(Parse({"bof3", "--fullscreen"}).fullscreen_override == true);
    CHECK(Parse({"bof3", "--windowed"}).fullscreen_override == false);

    const Options save_opt =
        Parse({"bof3", "--save-export", "c.mcr", "out.toml", "--slot", "2", "--format", "json"});
    CHECK(save_opt.save_cmd == "export" && save_opt.save_mcr == "c.mcr" &&
          save_opt.save_io == "out.toml" && save_opt.save_slot == 2 &&
          save_opt.save_format == "json");

    const Options typo = Parse({"bof3", "--headles"});
    CHECK(typo.parse_error.find("--headless") != std::string::npos);
    CHECK(!Parse({"bof3", "--definitely-not-a-switch"}).parse_error.empty());
}

void CheckCommandLine()
{
    CheckBasicOptions();
    CheckObserveOptions();
    CheckSwitchErrorsAndSaveFlags();
}

void CheckExtendedSettingsAndRebinds(const fs::path& file, const Settings& base, Keybindings& kept)
{
    Settings fast_cd = base;
    fast_cd.fast_cd_load = true;
#if BOF3_FEATURE_FAST_CD_LOAD
    CHECK(EffectiveFastCdLoad(Options{}, fast_cd));
    CHECK(!EffectiveFastCdLoad(Options{}, base));
    CHECK(EffectiveFastCdLoad(Parse({"bof3", "--fast-cd-load"}), base));
#else
    CHECK(!EffectiveFastCdLoad(Options{}, fast_cd));
#endif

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
    Keybindings reloaded_again;
    CHECK(LoadKeybindingsFile(file, reloaded_again, error));
    CHECK(reloaded_kb == reloaded_again);
    reloaded_again.keys[static_cast<std::size_t>(InputAction::FastForward)][0] = "RShift";
    CHECK(reloaded_kb != reloaded_again);
    CHECK(ReadSettings(file).disc == "/discs/updated");
}

int NonDefaultChoice(const SettingSpec& spec)
{
    for (const ChoiceOption& opt : spec.choices)
    {
        if (opt.value != spec.default_int)
        {
            return opt.value;
        }
    }
    return spec.default_int;
}

void MutateSettingToNonDefault(const SettingSpec& spec, Settings& mutated)
{
    if (spec.type == SettingType::Bool)
    {
        spec.set_bool(mutated, !spec.default_bool);
    }
    else if (spec.type == SettingType::Choice)
    {
        spec.set_int(mutated, NonDefaultChoice(spec));
    }
    else if (spec.type == SettingType::IntRange)
    {
        const int alt =
            spec.default_int == spec.int_max ? spec.int_min : spec.default_int + spec.int_step;
        spec.set_int(mutated, alt);
    }
    else if (spec.type == SettingType::FloatRange)
    {
        spec.set_float(mutated, spec.default_float > 0.5F ? 0.35F : 0.75F);
    }
    else if (spec.type == SettingType::String && spec.set_string != nullptr)
    {
        spec.set_string(mutated, "test-device");
    }
}

void CheckSettingMatches(const SettingSpec& spec, const Settings& actual, const Settings& expected)
{
    if (spec.type == SettingType::Bool)
    {
        CHECK(spec.get_bool(actual) == spec.get_bool(expected));
    }
    else if (spec.type == SettingType::Choice || spec.type == SettingType::IntRange)
    {
        CHECK(spec.get_int(actual) == spec.get_int(expected));
    }
    else if (spec.type == SettingType::FloatRange)
    {
        CHECK(std::abs(spec.get_float(actual) - spec.get_float(expected)) < 0.01F);
    }
    else if (spec.type == SettingType::String && spec.get_string != nullptr)
    {
        CHECK(spec.get_string(actual) == spec.get_string(expected));
    }
}

void CheckSingleVanillaSetting(const SettingSpec& spec, const Settings& vanilla_check)
{
    if (spec.type == SettingType::Bool && spec.get_bool != nullptr)
    {
        CHECK(!spec.get_bool(vanilla_check));
        return;
    }
    if ((spec.type == SettingType::IntRange || spec.type == SettingType::Choice) &&
        spec.get_int != nullptr)
    {
        const int expected =
            (spec.type == SettingType::IntRange && spec.int_min == 0) ? 0 : spec.default_int;
        CHECK(spec.get_int(vanilla_check) == expected);
        return;
    }
    if (spec.type == SettingType::FloatRange && spec.get_float != nullptr)
    {
        CHECK(spec.get_float(vanilla_check) == spec.default_float);
        return;
    }
    if (spec.type == SettingType::String && spec.get_string != nullptr)
    {
        CHECK(spec.get_string(vanilla_check) == spec.default_string);
    }
}

void CheckVanillaSettingsReset(const Settings& mutated)
{
    Settings vanilla_check = mutated;
    ApplyVanillaSettings(vanilla_check);
    for (const SettingSpec& spec : SettingsTable())
    {
        if (spec.vanilla_off)
        {
            CheckSingleVanillaSetting(spec, vanilla_check);
        }
    }
}

void CheckFaithfulDefaultsAndPreservation(const fs::path& folder)
{
    const Settings def{};
    CHECK(def.internal_res == 1U && def.aspect_mode == 4 && def.widescreen_mode == 0 &&
          !def.linear_filter && def.present_shader == 1 && def.tex_3d_filter == 0 &&
          def.texture_scale == 0 && def.dither_mode == 0 && !def.color_24bit &&
          def.post_aa_mode == 0 && def.display_effect == 0 && !def.flash_reduction &&
          def.vsync_mode == 1 && def.metrics_hud_mode == 0 && !def.show_fps &&
          !def.audio_low_pass && !def.mute_on_focus_loss && !def.rewind_enabled &&
          def.crash_backup_minutes == 0 && !def.fast_cd_load && def.message_speed == 1 &&
          !def.intro_fade && !def.battle_fast_forward && !def.skip_logo && !def.auto_save_area &&
          !def.turbo_confirm && def.cheats == CheatSettings{});

    ApplyRuntimeSettings(def);
    const frontend::VideoConfigSnapshot v = frontend::GetVideoConfigSnapshot();
    CHECK(v.internal_res == 1U && v.aspect_mode == frontend::AspectMode::ConsolePar &&
          v.output_filter == static_cast<int>(frontend::OutputFilter::Nearest) &&
          v.post_filter == static_cast<int>(frontend::PostFilter::None) &&
          v.tex_3d_filter == static_cast<int>(frontend::TextureFilter::Nearest) &&
          frontend::GetTextureScale() == 0 && v.dither_mode == 0 && !v.color_24bit &&
          !v.present_linear && !v.flash_reduction && v.vsync_mode == frontend::kVsyncOff &&
          !psx::IsFastCdLoadEnabled());

    const fs::path compat = folder / "compat_preserve.toml";
    std::ofstream(compat) << "[video]\ninternal_res = 4\ntexture_scale = \"2x\"\n"
                          << "[cheats]\nexp_multiplier = 4\n"
                          << "[custom_future]\nflag = true\n"
                          << "[audio]\nvolume = 0.75\n";
    Settings loaded = ReadSettings(compat);
    CHECK(std::abs(loaded.volume - 0.75F) < 0.01F);
#if !BOF3_FEATURE_VIDEO_FILTERS
    CHECK(loaded.internal_res == 1U);
#endif
#if !BOF3_FEATURE_TEXTURE_SCALE
    CHECK(loaded.texture_scale == 0);
#endif
#if !BOF3_FEATURE_CHEATS
    CHECK(loaded.cheats.exp_multiplier == 1);
#endif
    loaded.volume = 0.5F;
    CHECK(SaveSettings(compat, loaded));
    std::ifstream in(compat);
    const std::string saved((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    CHECK(saved.find("flag = true") != std::string::npos);
#if !BOF3_FEATURE_CHEATS
    CHECK(saved.find("exp_multiplier = 4") != std::string::npos);
#endif
#if !BOF3_FEATURE_TEXTURE_SCALE
    CHECK(saved.find("texture_scale = '2x'") != std::string::npos ||
          saved.find("texture_scale = \"2x\"") != std::string::npos);
#endif
}

void CheckSettingsTableRoundTrip(const fs::path& folder)
{
    Settings mutated;
    for (const SettingSpec& spec : SettingsTable())
    {
        if (spec.save_in_bulk && spec.id != "video.show_fps")
        {
            MutateSettingToNonDefault(spec, mutated);
        }
    }
    const fs::path table_file = folder / "table_roundtrip.toml";
    CHECK(SaveSettings(table_file, mutated));
    const Settings reloaded = ReadSettings(table_file);
    for (const SettingSpec& spec : SettingsTable())
    {
        if (spec.save_in_bulk && spec.id != "video.show_fps")
        {
            CheckSettingMatches(spec, reloaded, mutated);
        }
    }
    CheckVanillaSettingsReset(mutated);
    CheckFaithfulDefaultsAndPreservation(folder);
}

[[maybe_unused]] void CheckGeneratedDocBlock(const fs::path& path, std::string_view begin_tag,
                                             std::string_view end_tag, const std::string& expected)
{
    std::ifstream in(path);
    CHECK(in.is_open());
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const auto start = text.find(begin_tag);
    const auto stop = text.find(end_tag);
    CHECK(start != std::string::npos && stop != std::string::npos && stop > start);
    if (start != std::string::npos && stop != std::string::npos && stop > start)
    {
        const std::string_view actual = std::string_view(text).substr(
            start + begin_tag.size(), stop - (start + begin_tag.size()));
        CHECK(actual == expected);
    }
}

void CheckCompiledOutSettingsAndCli(const std::string& help_all)
{
    (void)help_all;
#if !(BOF3_FEATURE_CHEATS && BOF3_FEATURE_FAST_STORY && BOF3_FEATURE_REWIND &&                     \
      BOF3_FEATURE_FAST_FORWARD && BOF3_FEATURE_BATTLE_FAST_FORWARD && BOF3_FEATURE_HUD &&         \
      BOF3_FEATURE_INPUT_DISPLAY && BOF3_FEATURE_SCREENSHOT && BOF3_FEATURE_CRASH_RECORDER &&      \
      BOF3_FEATURE_CRASH_BACKUP && BOF3_FEATURE_AUTO_SAVE_AREA && BOF3_FEATURE_SKIP_LOGO &&        \
      BOF3_FEATURE_FAST_CD_LOAD && BOF3_FEATURE_WIDESCREEN && BOF3_FEATURE_VIDEO_FILTERS &&        \
      BOF3_FEATURE_TEXTURE_SCALE && BOF3_FEATURE_AUDIO_FILTERS)
    const std::string doc_out = FormatSettingsTomlMarkdown();
#if !BOF3_FEATURE_CHEATS
    CHECK(FindSetting("cheats.exp_multiplier") == nullptr &&
          doc_out.find("exp_multiplier") == std::string::npos);
#endif
#if !BOF3_FEATURE_VIDEO_FILTERS
    CHECK(FindSetting("video.internal_res") == nullptr &&
          help_all.find("--internal-res") == std::string::npos &&
          doc_out.find("internal_res") == std::string::npos);
#endif
#if !BOF3_FEATURE_FAST_STORY
    CHECK(FindSetting("gameplay.fast_story") == nullptr &&
          help_all.find("--fast-story") == std::string::npos);
#endif
#if !BOF3_FEATURE_CHEATS && !BOF3_FEATURE_FAST_STORY && !BOF3_FEATURE_REWIND &&                    \
    !BOF3_FEATURE_FAST_FORWARD && !BOF3_FEATURE_BATTLE_FAST_FORWARD && !BOF3_FEATURE_HUD &&        \
    !BOF3_FEATURE_INPUT_DISPLAY && !BOF3_FEATURE_SCREENSHOT && !BOF3_FEATURE_CRASH_RECORDER &&     \
    !BOF3_FEATURE_CRASH_BACKUP && !BOF3_FEATURE_AUTO_SAVE_AREA && !BOF3_FEATURE_SKIP_LOGO &&       \
    !BOF3_FEATURE_FAST_CD_LOAD && !BOF3_FEATURE_WIDESCREEN && !BOF3_FEATURE_VIDEO_FILTERS &&       \
    !BOF3_FEATURE_TEXTURE_SCALE && !BOF3_FEATURE_AUDIO_FILTERS
    CHECK(CompiledFeatureCatalog().empty());
#endif
#endif
}

void CheckSettingsTableDocsAndCli()
{
    const machine::Game test_game{
        .title = "Test Game",
        .short_name = "TEST",
        .serial = "SLUS-00001",
        .region = "USA",
        .boot_exe = "SLUS_000.01",
        .config_name = "bof3",
    };
    const std::string help_all = HelpText(true, test_game);
#if BOF3_FEATURE_CHEATS && BOF3_FEATURE_FAST_STORY && BOF3_FEATURE_REWIND &&                       \
    BOF3_FEATURE_FAST_FORWARD && BOF3_FEATURE_BATTLE_FAST_FORWARD && BOF3_FEATURE_HUD &&           \
    BOF3_FEATURE_INPUT_DISPLAY && BOF3_FEATURE_SCREENSHOT && BOF3_FEATURE_CRASH_RECORDER &&        \
    BOF3_FEATURE_CRASH_BACKUP && BOF3_FEATURE_AUTO_SAVE_AREA && BOF3_FEATURE_SKIP_LOGO &&          \
    BOF3_FEATURE_FAST_CD_LOAD && BOF3_FEATURE_WIDESCREEN && BOF3_FEATURE_VIDEO_FILTERS &&          \
    BOF3_FEATURE_TEXTURE_SCALE && BOF3_FEATURE_AUDIO_FILTERS
    const fs::path docs_dir = fs::path(__FILE__).parent_path().parent_path().parent_path() / "docs";
    CheckGeneratedDocBlock(docs_dir / "settings.md", "<!-- BEGIN GENERATED:settings -->\n\n",
                           "\n\n<!-- END GENERATED:settings -->", FormatSettingsTomlMarkdown());
    CheckGeneratedDocBlock(docs_dir / "tiers.md", "<!-- BEGIN GENERATED:tiers -->\n\n",
                           "\n<!-- END GENERATED:tiers -->", FormatFeaturesMarkdown());
#endif
    CheckCompiledOutSettingsAndCli(help_all);
    for (const SettingSpec& spec : SettingsTable())
    {
        CHECK(FindSetting(spec.id) == &spec && FindSettingByKey(spec.section, spec.key) == &spec);
        if (!spec.cli_flag.empty())
        {
            CHECK(FindSettingByCliFlag(spec.cli_flag) == &spec &&
                  help_all.find(spec.cli_flag) != std::string::npos);
        }
    }
#if BOF3_FEATURE_FAST_FORWARD
    if (const SettingSpec* ff = FindSetting("gameplay.fast_forward_speed");
        ff != nullptr && ff->normalize_int != nullptr)
    {
        CHECK(ff->normalize_int(0) == 0);
        CHECK(ff->normalize_int(2) == 2);
        CHECK(ff->normalize_int(3) == 3);
        CHECK(ff->normalize_int(4) == 4);
        CHECK(ff->normalize_int(8) == 8);
        CHECK(ff->normalize_int(16) == 16);
        CHECK(ff->normalize_int(32) == 32);
        CHECK(ff->normalize_int(64) == 32);
    }
#endif
}

void CheckPresentLayout()
{
    using frontend::AspectMode;
    using frontend::PresentLayout;
    using frontend::PresentRect;
    constexpr PresentRect kFull{0, 0, 320, 240};
    constexpr PresentRect kCrop{0, 30, 320, 180};
    constexpr float k4x3 = 4.0F / 3.0F;

    struct Case
    {
        int w;
        int h;
        AspectMode mode;
        PresentRect src;
        PresentRect dst;
    };

    constexpr std::array<Case, 20> kCases = {{
        {640, 360, AspectMode::FourThree, kFull, {80, 0, 480, 360}},
        {640, 360, AspectMode::Integer, kFull, {160, 60, 320, 240}},
        {640, 360, AspectMode::Stretch, kFull, {0, 0, 640, 360}},
        {640, 360, AspectMode::Crop16x9, kCrop, {0, 0, 640, 360}},
        {1280, 720, AspectMode::FourThree, kFull, {160, 0, 960, 720}},
        {1280, 720, AspectMode::Integer, kFull, {160, 0, 960, 720}},
        {1280, 720, AspectMode::Stretch, kFull, {0, 0, 1280, 720}},
        {1280, 720, AspectMode::Crop16x9, kCrop, {0, 0, 1280, 720}},
        {1920, 1080, AspectMode::FourThree, kFull, {240, 0, 1440, 1080}},
        {1920, 1080, AspectMode::Integer, kFull, {320, 60, 1280, 960}},
        {1920, 1080, AspectMode::Stretch, kFull, {0, 0, 1920, 1080}},
        {1920, 1080, AspectMode::Crop16x9, kCrop, {0, 0, 1920, 1080}},
        {2560, 1080, AspectMode::FourThree, kFull, {560, 0, 1440, 1080}},
        {2560, 1080, AspectMode::Integer, kFull, {640, 60, 1280, 960}},
        {2560, 1080, AspectMode::Stretch, kFull, {0, 0, 2560, 1080}},
        {2560, 1080, AspectMode::Crop16x9, kCrop, {320, 0, 1920, 1080}},
        {1080, 1920, AspectMode::FourThree, kFull, {0, 555, 1080, 810}},
        {1080, 1920, AspectMode::Integer, kFull, {60, 600, 960, 720}},
        {1080, 1920, AspectMode::Stretch, kFull, {0, 0, 1080, 1920}},
        {1080, 1920, AspectMode::Crop16x9, kCrop, {0, 656, 1080, 608}},
    }};
    for (const Case& c : kCases)
    {
        const PresentLayout got =
            frontend::ComputePresentLayout(c.mode, c.w, c.h, kFull, 320, 240, k4x3);
        CHECK(got.src == c.src && got.dst == c.dst);
    }
}

void CheckFastForwardAndMessageSpeed(const fs::path& folder)
{
    (void)folder;
#if BOF3_FEATURE_FAST_FORWARD && BOF3_FEATURE_FAST_STORY
    const fs::path speed_file = folder / "speed.toml";
    for (const int speed : {0, 2, 3, 4, 8, 16, 32, 99})
    {
        CHECK(UpdateConfigSection(speed_file, "gameplay",
                                  std::format("fast_forward_speed = {}\n", speed)));
        CHECK(std::cmp_equal(ReadSettings(speed_file).fast_forward_speed, std::min(speed, 32)));
    }
    CHECK(UpdateConfigSection(speed_file, "gameplay", "fast_story = true\n"));
    CHECK(ReadSettings(speed_file).message_speed == kInstantMessageSpeed);
    CHECK(
        UpdateConfigSection(speed_file, "gameplay", "fast_story = true\nmessage_speed = \"4\"\n"));
    CHECK(ReadSettings(speed_file).message_speed == 4);
    CHECK(SaveSettings(speed_file, ReadSettings(speed_file)));
    CHECK(ReadSettings(speed_file).message_speed == 4);
    Settings cli_settings;
    CHECK(ApplyCliSettingOverrides(Parse({"bof3", "--fast-story"}), cli_settings));
    CHECK(cli_settings.message_speed == kInstantMessageSpeed);
#endif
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
    CHECK(good.disc == "/games/bof3");
#if BOF3_FEATURE_VIDEO_FILTERS
    CHECK(good.internal_res == 2);
#endif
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
    CHECK(updated.disc == "/discs/updated" && updated.window_width == 960 &&
          updated.window_height == 720);
#if BOF3_FEATURE_VIDEO_FILTERS
    CHECK(updated.internal_res == 2);
#endif
    Keybindings kept;
    std::string error;
    CHECK(LoadKeybindingsFile(folder / "good.toml", kept, error));
    CHECK(kept.keys[static_cast<std::size_t>(PadButton::Cross)] == std::vector<std::string>{"J"});
    CheckExtendedSettingsAndRebinds(folder / "good.toml", updated, kept);
    CheckSettingsTableRoundTrip(folder);
    CheckSettingsTableDocsAndCli();
    CheckFastForwardAndMessageSpeed(folder);
    fs::remove_all(folder);
}

void CheckCliOverridesAndConfigPath()
{
    const fs::path folder = fs::temp_directory_path() / "bof3-cli-overrides";
    const Options resolved_cfg = Parse({"bof3"});
    CHECK(ResolveConfigPath(resolved_cfg, folder, "bof3") == (folder / "bof3.toml"));
    Settings cli_applied;
    const Options override_opt = Parse({"bof3", "--fullscreen",
#if BOF3_FEATURE_WIDESCREEN
                                        "--set", "video.aspect=crop_16_9",
#endif
                                        "--set", "audio.volume=0.5"});
    std::string override_err;
    CHECK(ApplyCliSettingOverrides(override_opt, cli_applied, &override_err));
    constexpr float kHalfVolume = 0.5F;
    CHECK(cli_applied.fullscreen && std::abs(cli_applied.volume - kHalfVolume) < 0.01F);
#if BOF3_FEATURE_WIDESCREEN
    constexpr int kCropAspectMode = 3;
    CHECK(cli_applied.aspect_mode == kCropAspectMode);
#endif
    CHECK(!ApplySettingAssignment(cli_applied, "unknown.key=1", &override_err));

    fs::create_directories(folder);
    const fs::path file = folder / "launch.toml";
    LaunchOverrides launch;
    launch.file.volume = kHalfVolume;
    CHECK(SaveSettings(file, launch.file));
    launch.launch = launch.file;
    CHECK(ApplyCliSettingOverrides(Parse({"bof3", "--mute-audio", "--set", "audio.volume=0.25"}),
                                   launch.launch, &override_err));
    Settings session = launch.launch;
    session.volume = 1.0F;
    CHECK(SaveSettings(file, session, &launch));
    const Settings saved = ReadSettings(file);
    CHECK(!saved.mute_output && std::abs(saved.volume - 1.0F) < 0.01F);
    fs::remove_all(folder);
}

void CheckRewindScrub()
{
    core::RewindBuffer rewind(
        core::RewindConfig{.max_memory_bytes = 65536U, .keyframe_interval = 4U});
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

void CheckRejectedSlotWrites(const fs::path& slot, const std::vector<std::uint8_t>& bytes)
{
    std::string err;
    // A regular file cannot also be a directory, even when running as root.
    CHECK(!WriteSnapshotBytes(slot / "blocked", bytes, nullptr, &err));
    CHECK(!err.empty());
    err.clear();
    // A temporary file can be written, but cannot replace the nonempty states directory.
    CHECK(!WriteSnapshotBytes(slot.parent_path(), bytes, nullptr, &err));
    CHECK(!err.empty());
    for (const auto& entry : fs::directory_iterator(slot.parent_path().parent_path()))
    {
        CHECK(entry.path() == slot.parent_path());
    }
}

void CheckCorruptSaveSlot(const fs::path& slot1)
{
    std::vector<std::uint8_t> raw;
    {
        std::ifstream in(slot1, std::ios::binary);
        raw.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }
    raw.pop_back();
    {
        std::ofstream out(slot1, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(raw.data()),
                  static_cast<std::streamsize>(raw.size()));
    }
    psx::SnapshotArchive loaded;
    std::string err;
    const SaveSlotSummary corrupt = InspectSaveSlotFile(slot1, 1);
    CHECK(corrupt.occupied && corrupt.corrupted);
    CHECK(ReadSaveSlotArchive(slot1, loaded, err) == psx::SnapshotError::TruncatedChunk);
    CHECK(DeleteSaveSlotFile(slot1));
    CHECK(!InspectSaveSlotFile(slot1, 1).occupied);
}

void CheckSuspendState(const fs::path& folder)
{
    const fs::path path = SuspendStatePath(folder);
    CHECK(InspectSuspendState(path) == SuspendStateStatus::Missing);
    fs::create_directories(path.parent_path());
    std::ofstream(path) << "unconsumed";
    CHECK(InspectSuspendState(path) == SuspendStateStatus::Present);
    CHECK(DeleteSaveSlotFile(path));
    CHECK(InspectSuspendState(path) == SuspendStateStatus::Missing);
#ifndef _WIN32
    // A symlink loop fails inspection even when tests run with elevated privileges.
    fs::create_symlink(path.filename(), path);
    CHECK(InspectSuspendState(path) == SuspendStateStatus::Failed);
#endif
}

void CheckSaveStateSlotsAndRewind()
{
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const fs::path folder = fs::temp_directory_path() / ("bof3-states-" + std::to_string(stamp));
    fs::create_directories(folder);

    CheckSuspendState(folder);
    const fs::path slot1 = SaveStatePath(folder, 1);
    CHECK(!InspectSaveSlotFile(slot1, 1).occupied);

    const std::array<std::uint8_t, 12> src_rgb = {
        255, 0, 0, 0, 255, 0, 0, 0, 255, 255, 255, 0,
    };
    const std::vector<std::uint8_t> thumb = DownscaleRgb24(src_rgb, 2, 2, 2, 2);
    CHECK(thumb.size() == 12U);

    const auto raw_meta = psx::EncodeSnapshotMeta({.image_count = 0U, .frame = 420U});
    psx::SnapshotWriter raw_writer(999U);
    CHECK(raw_writer.AddChunk(psx::kChunkMeta, raw_meta) == psx::SnapshotError::Ok);
    const std::vector<std::uint8_t> raw_bytes = raw_writer.Finish();

    const SnapshotSlotMeta slot_meta{
        .frame = 420U,
        .timestamp_sec = 1700000000LL,
        .thumb_w = 2U,
        .thumb_h = 2U,
        .thumb_rgb = thumb,
    };
    std::vector<std::uint8_t> with_slot;
    CHECK(AttachSlotMeta(raw_bytes, slot_meta, with_slot) == psx::SnapshotError::Ok);

    psx::SnapshotArchive archive;
    CHECK(psx::SnapshotArchive::Parse(with_slot, archive) == psx::SnapshotError::Ok);
    std::string err;
    CHECK(WriteSaveSlotArchive(slot1, archive, err) == psx::SnapshotError::Ok);
    CheckRejectedSlotWrites(slot1, with_slot);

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
    CHECK(psx::SerialInSystemCnf("BOOT = cdrom:\\SLUS_004.22;1\r\nTCB = 4\r\n") == "SLUS-00422");
    CHECK(psx::SerialInSystemCnf("BOOT = cdrom:\\SCES_012.34;1") == "SCES-01234");
    CHECK(!psx::SerialInSystemCnf("BOOT = cdrom:\\GAME.EXE;1"));
    const machine::Game test_game{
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

#if BOF3_FEATURE_VIDEO_FILTERS
    CHECK(EffectiveInternalRes(options, settings) == 3);

    options.dump_at = {VBlankAnchor{.event = {}, .offset = 60}};
    CHECK(EffectiveInternalRes(options, settings) == 1);
    options.internal_res = 4;
    options.internal_res_given = true;
    CHECK(EffectiveInternalRes(options, settings) == 4);
#else
    CHECK(EffectiveInternalRes(options, settings) == 1);
    options.internal_res = 4;
    options.internal_res_given = true;
    CHECK(EffectiveInternalRes(options, settings) == 1);
#endif
}

void CheckKeybindings()
{
    const Keybindings defaults = DefaultKeybindings();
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
    return psx::PadBit::FromPsyqMask(raw);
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
    pad.buttons[static_cast<std::size_t>(PadToken::Back)] = true;
    pad.buttons[static_cast<std::size_t>(PadToken::Start)] = true;
    const RouterOutput help = router.Update(0, pad);
    CHECK((help.shell_triggers & (1U << static_cast<std::size_t>(InputAction::Help))) != 0U);
    CHECK((help.game_pad & (Ps1Bit(PadButton::Start) | Ps1Bit(PadButton::Select))) == 0U);

    CHECK(router.Update(0, PadDeviceState{}).game_pad == 0U);
    pad = PadDeviceState{};
    pad.buttons[static_cast<std::size_t>(PadToken::LeftStick)] = true;
    pad.buttons[static_cast<std::size_t>(PadToken::RightStick)] = true;
    const RouterOutput menu = router.Update(0, pad);
    CHECK((menu.shell_triggers & (1U << static_cast<std::size_t>(InputAction::Menu))) != 0U);
    CHECK(!menu.radial_held && menu.game_pad == 0U);

    pad = PadDeviceState{};
    pad.buttons[static_cast<std::size_t>(PadToken::RightStick)] = true;
    pad.right_x = 0.90F;
    const RouterOutput radial = router.Update(0, pad);
    CHECK(radial.radial_held &&
          (radial.game_pad & (Ps1Bit(PadButton::R1) | Ps1Bit(PadButton::R3))) == 0U);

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

    PadDeviceState wake_pad{};
    wake_pad.buttons[static_cast<std::size_t>(PadToken::South)] = true;
    wake_pad.buttons[static_cast<std::size_t>(PadToken::LeftStick)] = true;
    wake_pad.buttons[static_cast<std::size_t>(PadToken::RightStick)] = true;
    router.SuppressCurrentHeld(0U, wake_pad);
    const RouterOutput suppressed = router.Update(0U, wake_pad);
    CHECK(suppressed.game_pad == 0U);
    CHECK(suppressed.shell_triggers == 0U);
    CHECK(router.Update(0U, PadDeviceState{}).game_pad == 0U);
    const RouterOutput after_release = router.Update(0U, pad);
    CHECK(after_release.game_pad == Ps1Bit(PadButton::Cross));
}

std::optional<std::int64_t> TitleAt500(std::string_view event, [[maybe_unused]] const void* user)
{
    return event == "image:etc/title" ? std::optional<std::int64_t>(500) : std::nullopt;
}

struct RouteRow
{
    const char* text;
    std::int64_t vblank;
    std::uint16_t mask;
};

constexpr std::uint16_t kRouteStart = 0x0008U;
constexpr std::uint16_t kRouteCross = 0x4000U;
constexpr std::array<RouteRow, 17> kRouteRows = {{
    {"# note\nat 100 hold start for 4\nat 200 tap cross\n", 100, kRouteStart},
    {"# note\nat 100 hold start for 4\nat 200 tap cross\n", 104, 0U},
    {"# note\nat 100 hold start for 4\nat 200 tap cross\n", 207, kRouteCross},
    {"# note\nat 100 hold start for 4\nat 200 tap cross\n", 208, 0U},
    {"wait image etc/title\nwait vblanks 10\nhold start for 2\n", 509, 0U},
    {"wait image etc/title\nwait vblanks 10\nhold start for 2\n", 510, kRouteStart},
    {"wait image etc/title\nwait vblanks 10\nhold start for 2\n", 512, 0U},
    {"step \"Hold\"\npress start\nwait vblanks 5\nrelease all\n", 4, kRouteStart},
    {"press start\nwait vblanks 5\nrelease all\n", 5, 0U},
    {"press cross every 20 for 50\n", 0, kRouteCross},
    {"press cross every 20 for 50\n", 8, 0U},
    {"press cross every 20 for 50\n", 40, kRouteCross},
    {"press cross every 20 for 50\n", 60, 0U},
    {"press cross every 20 until image etc/title\n", 20, kRouteCross},
    {"press cross every 20 until image etc/title\n", 500, 0U},
    {"press cross every 20 until image etc/title\nhold start for 3\n", 500, kRouteStart},
    {"wait until display 2 timeout 9\npress start\n", 700, 0U},
}};

void CheckRouteAnchorsAndNeutrality()
{
    for (const RouteRow& row : kRouteRows)
    {
        InputScript script;
        std::string error;
        CHECK(ParseInputScript(row.text, script, error));
        CHECK(SampleInputScript(script, row.vblank, TitleAt500) == row.mask);
    }
    for (const char* bad : {"jump\n", "hold start for\n", "hold bogus for 3\n", "wait image\n",
                            "press start every 4 for 9\n", "at x press start\n",
                            "wait vblanks -1\n", "press start every 20\n"})
    {
        InputScript script;
        std::string error;
        CHECK(!ParseInputScript(bad, script, error));
        CHECK(error.starts_with("line 1: "));
    }

    VBlankAnchor anchor;
    CHECK(ParseVBlankAnchor("1920", anchor) && anchor.event.empty() && anchor.offset == 1920);
    CHECK(ParseVBlankAnchor("image:etc/title+30", anchor) && anchor.event == "image:etc/title" &&
          anchor.offset == 30);
    CHECK(ParseVBlankAnchor("display:2", anchor) && anchor.event == "display:2" &&
          anchor.offset == 0);
    CHECK(!ParseVBlankAnchor("title+3", anchor));

    for (const InputSettingSpec& spec : InputSettingsRegistry())
    {
        CHECK(spec.kind == SettingClass::Comfort);
    }
}

void CheckWalkRouteHelper()
{
    static std::int32_t s_walk_x = 0;
    static std::int32_t s_walk_y = 0;
    s_walk_x = 0;
    s_walk_y = 0;
    const auto fake_pos = [](std::int32_t& x, std::int32_t& y)
    {
        x = s_walk_x;
        y = s_walk_y;
        return true;
    };
    InputScript walk_script;
    std::string walk_err;
    CHECK(ParseInputScript("walk up left until image etc/title timeout 600\n", walk_script,
                           walk_err));
    const auto up_left = static_cast<std::uint16_t>(psx::PadBit::kUp | psx::PadBit::kLeft);
    CHECK(SampleInputScript(walk_script, 0, TitleAt500, nullptr, fake_pos) == up_left);
    CHECK(SampleInputScript(walk_script, 24, TitleAt500, nullptr, fake_pos) == psx::PadBit::kUp);
    s_walk_x = 0x10000;
    CHECK(SampleInputScript(walk_script, 60, TitleAt500, nullptr, fake_pos) == up_left);
    CHECK(SampleInputScript(walk_script, 500, TitleAt500, nullptr, fake_pos) == 0U);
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

#ifdef BOF3_WITH_SIM
class CFakeSimSetup final : public machine::ISimSetup
{
public:
    bool Load(const fs::path& path, std::string& error) override
    {
        return sim::LoadSimSetupToml(path, applied, error);
    }

    [[nodiscard]] bool Active() const noexcept override { return applied.Active(); }

    bool Apply() override
    {
        ++calls;
        return true;
    }

    sim::SimSetup applied;
    int calls = 0;
};

void CheckSimSetupToml()
{
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const fs::path folder = fs::temp_directory_path() / ("bof3-sim-" + std::to_string(stamp));
    fs::create_directories(folder);
    const fs::path file = folder / "case.toml";
    std::ofstream(file) << "area = 24\n"
                        << "scenario = 0\n"
                        << "battle_group = 1\n"
                        << "magic = 12\n"
                        << "menu = 1\n"
                        << "level = 99\n"
                        << "zenny = 9999999\n"
                        << "party = [1, 0, 2]\n"
                        << "inventory = \"full\"\n"
                        << "counters = \"max\"\n"
                        << "video_mode = \"PAL\"\n"
                        << "rng_seed = 42\n";
    CFakeSimSetup fake;
    machine::ISimSetup& iface = fake;
    std::string error;
    CHECK(iface.Load(file, error) && error.empty() && iface.Active());
    const sim::SimSetup& parsed = fake.applied;
    CHECK(parsed.area == 24 && parsed.scenario == 0 && parsed.battle_group == 1 &&
          parsed.magic == 12 && parsed.menu == 1 && parsed.level == 99 && parsed.zenny == 9999999 &&
          parsed.inventory == "full" && parsed.counters == "max" && parsed.video_mode == "pal" &&
          parsed.has_rng_seed && parsed.rng_seed == 42U);
    CHECK((parsed.party == std::vector<std::uint8_t>{1U, 0U, 2U}));
    CHECK(iface.Apply() && fake.calls == 1);
    std::error_code ec;
    fs::remove_all(folder, ec);
}
#endif

void CheckDecoupledHostLoopMetrics()
{
    core::FrameClock clock(core::VideoStandard::Ntsc);
    MetricsTracker tracker;
    constexpr std::int64_t kHostStepNs = 6'944'444;
    constexpr float kHostStepMs = 6.944444F;
    constexpr float kSimCostMs = 1.5F;
    std::size_t host_only_frames = 0U;
    std::size_t sim_frames = 0U;

    for (std::size_t i = 0U; i < MetricsTracker::kHistorySize; ++i)
    {
        const core::StepPlan plan = clock.Advance(kHostStepNs);
        if (plan.vblanks == 0U)
        {
            ++host_only_frames;
        }
        else
        {
            ++sim_frames;
        }
        tracker.PushSample(FrameSample{
            .total_ms = kHostStepMs,
            .sim_ms = plan.vblanks > 0U ? kSimCostMs : 0.0F,
            .gpu_ms = 0.5F,
            .present_ms = 0.2F,
            .vblanks = plan.vblanks,
        });
    }
    CHECK(host_only_frames > 0U && sim_frames > 0U);
    const MetricsSummary s = tracker.ComputeSummary();
    CHECK(std::fabs(s.display_fps - 144.0F) < 0.5F);
    CHECK(std::fabs(s.sim_hz - 59.94F) < 0.6F);
    CHECK(std::fabs(s.one_pct_low_fps - 144.0F) < 0.5F);
    CHECK(s.jitter_ms < 0.05F);
    CHECK(std::fabs(s.sim_avg_ms - kSimCostMs) < 0.05F);
}

#if BOF3_FEATURE_CHEATS
void CheckTurboConfirmAndClamp()
{
    CHECK(ClampCheatMultiplier(-5) == kMinCheatMultiplier);
    CHECK(ClampCheatMultiplier(99) == kMaxCheatMultiplier);
    CHECK(ClampCheatMultiplier(4) == 4);
    CHECK(NextCheatMultiplier(1) == 2 && NextCheatMultiplier(2) == 4 &&
          NextCheatMultiplier(4) == 8 && NextCheatMultiplier(8) == 1);

    constexpr std::uint16_t kCross = 0x4000U;
    constexpr std::uint16_t kUp = 0x0010U;
    TurboConfirm turbo{};
    CHECK(turbo.Apply(kCross | kUp, false, 1, kCross) == (kCross | kUp));
    CHECK(turbo.held_frames == 0U);

    // Short taps (including on odd frames) pass through unmodified without dropping or repeating.
    CHECK(turbo.Apply(kCross | kUp, true, 1, kCross) == (kCross | kUp));
    CHECK(turbo.Apply(kCross | kUp, true, 1, kCross) == (kCross | kUp));
    CHECK(turbo.held_frames == 1U);
    CHECK(turbo.Apply(kUp, true, 2, kCross) == kUp);
    CHECK(turbo.held_frames == 0U);

    // Holding past kTurboConfirmDelayFrames keeps Cross solid during the delay, then pulses.
    for (std::uint32_t f = 0; f < kTurboConfirmDelayFrames; ++f)
    {
        CHECK(turbo.Apply(kCross | kUp, true, static_cast<std::int64_t>(10 + f), kCross) ==
              (kCross | kUp));
    }
    const std::int64_t after_delay =
        std::int64_t{10} + static_cast<std::int64_t>(kTurboConfirmDelayFrames);
    CHECK(turbo.Apply(kCross | kUp, true, after_delay, kCross) == kUp);
    CHECK(turbo.Apply(kCross | kUp, true, after_delay + 1, kCross) == (kCross | kUp));
    CHECK(turbo.Apply(kCross | kUp, true, after_delay + 2, kCross) == kUp);
    CHECK(turbo.Apply(kCross | kUp, false, after_delay + 3, kCross) == (kCross | kUp));
    CHECK(turbo.held_frames == 0U);
}
#endif

#if BOF3_FEATURE_CHEATS && BOF3_FEATURE_FAST_STORY && BOF3_FEATURE_REWIND &&                       \
    BOF3_FEATURE_FAST_FORWARD && BOF3_FEATURE_BATTLE_FAST_FORWARD && BOF3_FEATURE_HUD &&           \
    BOF3_FEATURE_INPUT_DISPLAY && BOF3_FEATURE_SCREENSHOT && BOF3_FEATURE_CRASH_RECORDER &&        \
    BOF3_FEATURE_CRASH_BACKUP && BOF3_FEATURE_AUTO_SAVE_AREA && BOF3_FEATURE_SKIP_LOGO &&          \
    BOF3_FEATURE_WIDESCREEN && BOF3_FEATURE_VIDEO_FILTERS && BOF3_FEATURE_TEXTURE_SCALE &&         \
    BOF3_FEATURE_AUDIO_FILTERS
std::size_t CurrentHeapUsedBytes()
{
#if defined(__GLIBC__)
    return static_cast<std::size_t>(::mallinfo2().uordblks);
#else
    return 0U;
#endif
}

void CheckPayForUseFeature(IFeature& feature, const std::function<void()>& exercise)
{
    CHECK(feature.HeapBytes() == 0U && !feature.IsEnabled());
    const std::size_t before = CurrentHeapUsedBytes();
    feature.Enable();
    exercise();
    const std::size_t on_reported = feature.HeapBytes();
    const std::size_t on_heap = CurrentHeapUsedBytes();
    CHECK(on_reported > 0U && feature.IsEnabled());
    feature.Disable();
    const std::size_t after = CurrentHeapUsedBytes();
    CHECK(feature.HeapBytes() == 0U && !feature.IsEnabled());
    CHECK(after <= before + 4096U);
    std::printf("pay-for-use %.*s: off=%zu on_reported=%zu on_heap_delta=%td after_delta=%td\n",
                static_cast<int>(feature.Name().size()), feature.Name().data(), feature.HeapBytes(),
                on_reported,
                static_cast<std::ptrdiff_t>(on_heap) - static_cast<std::ptrdiff_t>(before),
                static_cast<std::ptrdiff_t>(after) - static_cast<std::ptrdiff_t>(before));
}

Settings AllFeaturesEnabledSettings()
{
    Settings s{};
    s.rewind_enabled = true;
    s.fast_forward_speed = 4;
    s.input_display = true;
    s.crash_backup_minutes = 5;
    s.metrics_hud_mode = 2;
    s.auto_save_area = true;
    s.message_speed = kInstantMessageSpeed;
    s.battle_fast_forward = true;
    s.skip_logo = true;
    s.widescreen_mode = 2;
    s.texture_scale = 2;
    s.texture_scale_algo = 1;
    s.aa_mode = 2;
    s.tex_3d_filter = 3;
    s.present_shader = 7;
    s.post_aa_mode = 2;
    s.dither_mode = 3;
    s.color_24bit = true;
    s.chroma_smooth = true;
    s.audio_low_pass = true;
    s.cheats.no_random_encounters = true;
    return s;
}

void CheckFeatureCatalogAndVanillaState(std::span<IFeature* const> all)
{
    const auto catalog = CompiledFeatureCatalog();
    for (IFeature* f : all)
    {
        const auto it = std::ranges::find_if(catalog, [f](const FeatureModuleEntry& entry)
                                             { return entry.name == f->Name(); });
        CHECK(it != catalog.end() && it->vanilla_off == f->VanillaDisabled() &&
              it->needs_refactored_game == f->NeedsRefactoredGame());
        if (f->VanillaDisabled())
        {
            CHECK(!f->IsEnabled() && f->HeapBytes() == 0U);
        }
    }
}

void CheckVanillaFeaturesOff(const fs::path& tmp)
{
    CCheats cheats;
    CRewindFeature rewind(core::RewindConfig{.max_memory_bytes = 262144U, .keyframe_interval = 4U});
    CFastForwardFeature ff;
    CInputDisplayFeature input_disp;
    CScreenshotFeature shot;
    CCrashRecorderFeature crash_rec;
    crash_rec.Configure(CrashReporterConfig{.hang_timeout_seconds = 0, .install_handlers = false});
    CHudFeature hud;
    CCrashBackupFeature backup;
    backup.Configure(tmp / "backup");
    CAutoSaveAreaFeature area_save;
    area_save.Configure(tmp / "autosave", "emi/world");
    CFastStoryFeature fast_story;
    CBattleFastForwardFeature battle_ff;
    CLogoSkipFeature logo_skip;
    CWidescreenFeature widescreen;
    CTextureScaleFeature tex_scale;
    CVideoFiltersFeature video_filters;
    CAudioFiltersFeature audio_filters;

    const std::array<IFeature*, 16> all = {
        &cheats,       &rewind,    &ff,         &input_disp, &shot,
        &crash_rec,    &hud,       &backup,     &area_save,  &fast_story,
        &battle_ff,    &logo_skip, &widescreen, &tex_scale,  &video_filters,
        &audio_filters};
    CFeatureRegistry reg;
    for (IFeature* f : all)
    {
        reg.Register(*f);
    }
    CHECK(reg.Size() == all.size() && reg.EnabledCount() == 0U && reg.TotalHeapBytes() == 0U);
    reg.EnableAll(/*vanilla=*/true);
    reg.OnSettingsAll(AllFeaturesEnabledSettings(), /*vanilla=*/true);
    CheckFeatureCatalogAndVanillaState(all);
    CHECK(shot.IsEnabled() && shot.HeapBytes() == 0U);
    reg.DisableAll();
}

void CheckPayForUseFeatures()
{
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const fs::path tmp = fs::temp_directory_path() / ("bof3-pfu-" + std::to_string(stamp));
    fs::create_directories(tmp);
    CheckVanillaFeaturesOff(tmp);

    CRewindFeature rewind(core::RewindConfig{.max_memory_bytes = 262144U, .keyframe_interval = 4U});
    CCrashRecorderFeature crash_rec;
    crash_rec.Configure(CrashReporterConfig{.hang_timeout_seconds = 0, .install_handlers = false});
    CHudFeature hud;
    CCrashBackupFeature backup;
    backup.Configure(tmp / "backup");
    CAutoSaveAreaFeature area_save;
    area_save.Configure(tmp / "autosave", "emi/world");
    std::vector<std::uint8_t> payload(65536U, 0x5AU);

    struct HeapRow
    {
        IFeature* feature;
        std::function<void()> exercise;
    };

    const std::array<HeapRow, 5> heap_rows = {{
        {&rewind,
         [&]
         {
             for (std::uint64_t i = 0; i < 8U; ++i)
             {
                 payload[0] = static_cast<std::uint8_t>(i);
                 CHECK(rewind.Buffer()->Push(i * 15U, payload));
             }
         }},
        {&crash_rec, [&] { crash_rec.Reporter()->RecordVBlank(1U, 0U); }},
        {&hud,
         [&]
         {
             hud.Metrics()->PushSample(
                 FrameSample{.total_ms = 16.6F, .sim_ms = 2.0F, .vblanks = 1U});
         }},
        {&backup, [&] { backup.ScratchBuffer().assign(32768U, 0xA5U); }},
        {&area_save, [&] { area_save.Writer().ScratchBuffer().assign(32768U, 0x5AU); }},
    }};
    for (const HeapRow& row : heap_rows)
    {
        CheckPayForUseFeature(*row.feature, row.exercise);
    }
    fs::remove_all(tmp);
}

struct CheatHookSpy
{
    bool no_enc = false;
    int restore = 0;
    int zenny_req = 0;
    int exp = 0;
    int zenny = 0;
    int drop = 0;
    int story_on = 0;
    int story_off = 0;
};

CheatHookSpy& ActiveCheatSpy()
{
    static CheatHookSpy s_spy;
    return s_spy;
}

const machine::GameCheats& SpyCheatHooks()
{
    static constexpr machine::GameCheats kHooks{
        .set_no_encounters = [](bool on) { ActiveCheatSpy().no_enc = on; },
        .restore_party_hp_ap = []() { ++ActiveCheatSpy().restore; },
        .grant_max_zenny = []() { ++ActiveCheatSpy().zenny_req; },
        .apply_multipliers =
            [](int e, int z, int d)
        {
            ActiveCheatSpy().exp = e;
            ActiveCheatSpy().zenny = z;
            ActiveCheatSpy().drop = d;
        },
        .apply_message_speed = [](int multiplier)
        { multiplier != 1 ? ++ActiveCheatSpy().story_on : ++ActiveCheatSpy().story_off; },
    };
    return kHooks;
}

void CheckCheatsAndFastStory()
{
    CheatHookSpy& spy = ActiveCheatSpy();
    spy = CheatHookSpy{};
    CCheats cheats(&SpyCheatHooks());
    CFastStoryFeature fast_story(&SpyCheatHooks());
    CFeatureRegistry reg;
    reg.Register(cheats);
    reg.Register(fast_story);

    Settings s{};
    s.message_speed = kInstantMessageSpeed;
    s.cheats = CheatSettings{.no_random_encounters = true,
                             .exp_multiplier = 25,
                             .zenny_multiplier = 3,
                             .drop_rate_multiplier = 0};
    reg.EnableAll(false);
    reg.OnSettingsAll(s, false);
    cheats.RequestRestoreParty();
    cheats.RequestMaxZenny();

    reg.OnVBlankAll(
        FeatureVBlankContext{.frame = 1, .vsync = 1U, .presented = true, .before_step = false});
    CHECK(spy.story_on == 0);
    reg.OnVBlankAll(
        FeatureVBlankContext{.frame = 2, .vsync = 2U, .presented = true, .before_step = true});
    CHECK(spy.no_enc && spy.restore == 1 && spy.zenny_req == 1 && spy.story_on == 1);
    CHECK(spy.exp == kMaxCheatMultiplier && spy.zenny == 3 && spy.drop == kMinCheatMultiplier);
    reg.OnVBlankAll(
        FeatureVBlankContext{.frame = 3, .vsync = 3U, .presented = true, .before_step = true});
    CHECK(spy.restore == 1 && spy.zenny_req == 1);
    reg.OnSettingsAll(s, true);
    CHECK(spy.story_off == 1);
    reg.DisableAll();
}

void CheckAreaAutoSaveAndBackup()
{
    const std::array<machine::ProgramImage, 2> imgs = {{
        MakeBossImage("emi/world00/area024/14", {}, kFirstWordA, kFirstWordA),
        MakeBossImage("emi/battle/battle/03", {}, kTable, kFirstWordB),
    }};
    machine::OverlayRegistry ov(imgs);
    CBattleFastForwardFeature battle_ff;
    battle_ff.ConfigurePrefixes("emi/battle/", "emi/boss/");
    Settings s{};
    s.battle_fast_forward = true;
    s.fast_forward_speed = kMaxFastForwardSpeed;
    s.auto_save_area = true;
    battle_ff.OnSettings(s);
    ov.Activate(imgs[0]);
    battle_ff.OnImagesChanged(ov);
    CHECK(!battle_ff.IsBattleActive() && battle_ff.ActiveSteps() == 0U);
    ov.Activate(imgs[1]);
    battle_ff.OnImagesChanged(ov);
    CHECK(battle_ff.IsBattleActive() && battle_ff.ActiveSteps() == kMaxFastForwardSpeed);

    const fs::path tmp = fs::temp_directory_path() / "bof3-feat-behav-test";
    fs::remove_all(tmp);
    fs::create_directories(tmp);
    CAutoSaveAreaFeature area_save;
    area_save.Configure(tmp / "auto", "emi/world");
    area_save.OnSettings(s);
    ov.Activate(imgs[0]);
    area_save.OnImagesChanged(ov);
    CHECK(!area_save.ShouldCapture(10U));
    CHECK(area_save.ShouldCapture(10U + CAutoSaveAreaFeature::kAreaSettleVBlanks));
    const std::array<std::uint8_t, 4> snap_bytes = {1U, 2U, 3U, 4U};
    CHECK(area_save.Writer().Commit(area_save.SavePath(), nullptr, snap_bytes));
    area_save.MarkCaptured();
    CHECK(fs::exists(AutoSaveStatePath(tmp / "auto")) && !area_save.ShouldCapture(500U));

    CCrashBackupFeature backup;
    backup.Configure(tmp / "bak");
    backup.Enable();
    backup.ScratchBuffer().assign(32768U, 0xA5U);
    CHECK(backup.CommitCapture(nullptr, 100U, 1U) && backup.HeapBytes() == 0U &&
          fs::exists(backup.BackupPath()));
    backup.Enable();
    backup.BeginSession(true, false);
    CHECK(!backup.HasPendingPrompt() && fs::exists(backup.MarkerPath()));
    backup.BeginSession(true, false);
    CHECK(backup.HasPendingPrompt());
    backup.EndSession();
    CHECK(!fs::exists(backup.MarkerPath()));
    fs::remove_all(tmp);
}

void CheckFaithfulLookPresetMatchesVanilla()
{
    Settings custom{};
    custom.widescreen_mode = 2;
    ApplyLookPreset(custom, static_cast<int>(LookPreset::Faithful));
    Settings vanilla{};
    vanilla.widescreen_mode = 2;
    vanilla.internal_res = 4U;
    vanilla.aa_mode = 2;
    vanilla.post_aa_mode = 0;
    vanilla.display_effect = 2;
    ApplyVanillaSettings(vanilla);
    CHECK(custom.widescreen_mode == 2);
    CHECK(vanilla.widescreen_mode == 0);
    CHECK(custom.internal_res == vanilla.internal_res &&
          custom.aspect_mode == vanilla.aspect_mode && custom.aa_mode == vanilla.aa_mode &&
          custom.texture_scale == vanilla.texture_scale &&
          custom.texture_scale_algo == vanilla.texture_scale_algo &&
          custom.tex_3d_filter == vanilla.tex_3d_filter &&
          custom.present_shader == vanilla.present_shader &&
          custom.post_aa_mode == vanilla.post_aa_mode &&
          custom.display_effect == vanilla.display_effect &&
          custom.dither_mode == vanilla.dither_mode && custom.color_24bit == vanilla.color_24bit &&
          custom.chroma_smooth == vanilla.chroma_smooth &&
          custom.linear_filter == vanilla.linear_filter);
    CHECK(DetectLookPreset(custom) == static_cast<int>(LookPreset::Faithful));
}

void CheckFeatureBehaviors()
{
    CheckCheatsAndFastStory();
    CheckAreaAutoSaveAndBackup();

    static int s_ws_extra = -1;
    static int s_tex_scale = -1;
    static int s_tex_algo = -1;
    s_ws_extra = s_tex_scale = s_tex_algo = -1;
    CWidescreenFeature widescreen;
    widescreen.BindApply([](int /*aspect*/, int extra) { s_ws_extra = extra; });
    CTextureScaleFeature tex_scale;
    tex_scale.BindApply(
        [](int scale, int algo)
        {
            s_tex_scale = scale;
            s_tex_algo = algo;
        });
    CFeatureRegistry host_reg;
    host_reg.Register(widescreen);
    host_reg.Register(tex_scale);
    Settings s{};
    s.widescreen_mode = 2;
    s.texture_scale = 4;
    s.texture_scale_algo = 2;
    host_reg.OnSettingsAll(s, false);
    CHECK(s_ws_extra == 54 && s_tex_scale == 4 && s_tex_algo == 2);
    s.widescreen_mode = 4;
    host_reg.OnSettingsAll(s, false);
    CHECK(s_ws_extra == CWidescreenFeature::kExtraColsAuto);
    s.widescreen_mode = 5;
    host_reg.OnSettingsAll(s, false);
    CHECK(s_ws_extra == 80);
    host_reg.OnSettingsAll(s, true);
    CHECK(s_ws_extra == 0 && s_tex_scale == 0 && s_tex_algo == 0);

    for (int preset = 0; preset <= static_cast<int>(LookPreset::ModernHd); ++preset)
    {
        Settings ps{};
        ps.widescreen_mode = 2;
        ApplyLookPreset(ps, preset);
        CHECK(ps.widescreen_mode == 2);
        CHECK(DetectLookPreset(ps) == preset);
    }
    Settings custom{};
    ApplyLookPreset(custom, static_cast<int>(LookPreset::ModernHd));
    custom.post_aa_mode = 0;
    custom.display_effect = 3;
    CHECK(DetectLookPreset(custom) == static_cast<int>(LookPreset::Custom));
    CheckFaithfulLookPresetMatchesVanilla();
}
#endif

void CheckClockDrift(core::VideoStandard std, std::int64_t hz, std::int64_t frames,
                     std::uint64_t want)
{
    constexpr std::int64_t kSec = 1'000'000'000;
    core::FrameClock clock(std);
    std::int64_t prev_ns = 0;
    std::uint64_t sum = 0;
    bool ok = true;
    for (std::int64_t i = 0; i < frames; ++i)
    {
        const std::int64_t next_ns = ((i + 1) * kSec) / hz;
        const core::StepPlan p = clock.Advance(next_ns - prev_ns);
        prev_ns = next_ns;
        sum += p.vblanks;
        ok = ok && p.vblanks <= 1U && !p.clamped && p.alpha >= 0.0 && p.alpha < 1.0 &&
             p.time_to_next_tick_ns > 0;
    }
    CHECK(ok && sum == want && clock.TotalVBlanks() == want);
}

void CheckFrameClockCadenceAndPause()
{
    constexpr std::int64_t kMs = 1'000'000;
    constexpr std::int64_t kSec = 1'000'000'000;
    CheckClockDrift(core::VideoStandard::Ntsc, 60, 30000, 29913U);
    CheckClockDrift(core::VideoStandard::Ntsc, 120, 60000, 29913U);
    CheckClockDrift(core::VideoStandard::Pal, 60, 6000, 5000U);

    core::FrameClock clock(core::VideoStandard::Pal);
    const core::StepPlan half = clock.Advance(10 * kMs);
    CHECK(half.vblanks == 0U && std::abs(half.alpha - 0.5) <= 1e-9 &&
          half.time_to_next_tick_ns == 10 * kMs);
    clock.RequestSingleStep();
    clock.SetPaused(true);
    const core::StepPlan frozen = clock.Advance(10 * kSec);
    CHECK(frozen.vblanks == 0U && !frozen.clamped && std::abs(frozen.alpha - 0.5) <= 1e-9);
    clock.RequestSingleStep();
    CHECK(clock.Advance(0).vblanks == 1U && clock.TotalVBlanks() == 1U);
    CHECK(clock.Advance(20 * kMs).vblanks == 0U);

    clock.SetPaused(false);
    clock.SetSpeedScale(2.0);
    CHECK(clock.Advance(20 * kMs).vblanks == 2U);
    clock.SetSpeedScale(1.0);
    const core::StepPlan stall = clock.Advance(10 * kSec);
    CHECK(stall.clamped && stall.vblanks == core::FrameClock::kDefaultMaxCatchupTicks &&
          stall.alpha == 0.0);
    clock.SetTickRate({100'000'000, 1});
    CHECK(clock.Rate() == core::TickRateFor(core::VideoStandard::Ntsc));
    clock.SetMaxFrameDtNs(0);
    const core::StepPlan overflow = clock.Advance(std::numeric_limits<std::int64_t>::max());
    CHECK(overflow.clamped && overflow.vblanks == core::FrameClock::kDefaultMaxCatchupTicks);
}

void CheckMetricsRingAndFormatStack()
{
    auto near = [](float a, float b, float eps = 0.05F) { return std::fabs(a - b) <= eps; };
    MetricsTracker tracker;
    CHECK(tracker.Count() == 0U && tracker.ComputeSummary().display_fps == 0.0F);
    for (std::size_t i = 0U; i < 60U; ++i)
    {
        tracker.PushSample(FrameSample{.total_ms = 100.0F, .vblanks = 1U});
    }
    for (std::size_t i = 1U; i <= MetricsTracker::kHistorySize; ++i)
    {
        tracker.PushSample(FrameSample{.total_ms = static_cast<float>(i),
                                       .spu_pull_us = static_cast<float>(i * 2U),
                                       .vblanks = 1U});
    }
    CHECK(tracker.Count() == MetricsTracker::kHistorySize);
    CHECK(near(tracker.SampleAt(0U).total_ms, 1.0F) && near(tracker.Latest().total_ms, 240.0F));
    const MetricsSummary s = tracker.ComputeSummary();
    CHECK(near(s.min_ms, 1.0F) && near(s.max_ms, 240.0F) && near(s.avg_ms, 120.5F));
    CHECK(near(s.p95_ms, 228.0F) && near(s.p99_ms, 238.0F));
    CHECK(near(s.one_pct_low_fps, 1000.0F / 239.0F) && s.jitter_ms > 60.0F &&
          near(s.spu_max_us, 480.0F));

    const std::string_view long_name =
        "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef_EXTRA";
    tracker.SetActiveOverlay(long_name);
    CHECK(tracker.ActiveOverlay().size() == MetricsTracker::kOverlayNameCapacity - 1U);
    const auto clipped = FormatStack<8>("1234567890");
    CHECK(clipped.Size() == 7U && clipped.View() == "1234567" && clipped.CStr()[7] == '\0');
}

void CheckInputStepSummary()
{
    auto near = [](float a, float b, float eps = 0.05F) { return std::fabs(a - b) <= eps; };
    MetricsTracker tracker;
    const MetricsSummary empty = tracker.ComputeSummary();
    CHECK(empty.input_step_avg_ms == 0.0F && empty.input_step_max_ms == 0.0F);
    tracker.PushSample(FrameSample{.total_ms = 16.0F, .input_step_ms = 0.5F, .vblanks = 1U});
    tracker.PushSample(FrameSample{.total_ms = 16.0F, .input_step_ms = 99.0F, .vblanks = 0U});
    tracker.PushSample(FrameSample{.total_ms = 16.0F, .input_step_ms = 1.5F, .vblanks = 3U});
    tracker.PushSample(FrameSample{.total_ms = 16.0F, .input_step_ms = 1.0F, .vblanks = 1U});
    const MetricsSummary s = tracker.ComputeSummary();
    CHECK(near(s.input_step_avg_ms, 1.0F) && near(s.input_step_max_ms, 1.5F));
    CHECK(near(tracker.Latest().input_step_ms, 1.0F));
}

void CheckDigestLogAndFnv()
{
    constexpr std::uint64_t kEmptyFnv = 0xcbf29ce484222325ULL;
    constexpr std::uint64_t kFoobarFnv = 0x85944171f73967e8ULL;
    constexpr std::array<std::uint8_t, 6> kFoobar = {'f', 'o', 'o', 'b', 'a', 'r'};
    CHECK(core::Fnv1a64({}) == kEmptyFnv && core::Fnv1a64(kFoobar) == kFoobarFnv);

    std::array<std::uint8_t, 16> ram{};
    std::array<std::uint8_t, 8> scratch{};
    std::array<std::uint8_t, 16> vram{};
    std::array<std::uint8_t, 16> spu{};
    std::array<std::int16_t, 4> pcm{100, -200, 300, -400};
    const frontend::VBlankDigests base =
        frontend::ComputeVBlankDigests(42U, ram, scratch, vram, spu, pcm);
    const frontend::VBlankDigests empty = frontend::ComputeVBlankDigests(0U, {}, {}, {}, {}, {});
    CHECK(base.ram != 0ULL && empty.ram == 0ULL && empty.audio_pcm == core::kFnv1a64OffsetBasis);

    ram[7] ^= 0x01U;
    const frontend::VBlankDigests mut =
        frontend::ComputeVBlankDigests(42U, ram, scratch, vram, spu, pcm);
    CHECK(mut.ram != base.ram && mut.vram == base.vram && mut.audio_pcm == base.audio_pcm);
    pcm[2] = 301;
    CHECK(frontend::ComputeVBlankDigests(42U, ram, scratch, vram, spu, pcm).audio_pcm !=
          base.audio_pcm);

    const std::string line = frontend::FormatDigestLine(frontend::VBlankDigests{
        .vblank = 7U,
        .ram = 0x0123456789abcdefULL,
        .scratchpad = 0x0000000000000001ULL,
        .vram = 0xfedcba9876543210ULL,
        .spu_ram = 0x0ULL,
        .audio_pcm = kEmptyFnv,
    });
    CHECK(line == "7\t0123456789abcdef\t0000000000000001\tfedcba9876543210\t0000000000000000\t"
                  "cbf29ce484222325\n");
}

void CheckAudioLowPass()
{
    const float alpha = LowPassAlphaForRate(44100U);
    CHECK(alpha > 0.1F && alpha < 0.9F);
    std::array<float, 32> nyquist{};
    for (std::size_t i = 0; i < nyquist.size(); i += 2U)
    {
        const float v = ((i / 2U) & 1U) == 0U ? 1.0F : -1.0F;
        nyquist[i] = v;
        nyquist[i + 1U] = v;
    }
    std::array<float, 2> state{0.0F, 0.0F};
    ApplyAudioLowPassFloat(nyquist, alpha, state);
    CHECK(std::abs(nyquist[30]) < 0.7F);

    std::array<std::int16_t, 32> dc{};
    dc.fill(10000);
    state = {0.0F, 0.0F};
    ApplyAudioLowPassS16(dc, alpha, state);
    CHECK(dc[30] > 9900);
}

}

void CheckDynamicChoices()
{
    const SettingSpec* dev_spec = FindSettingByKey("audio", "device");
    CHECK(dev_spec != nullptr && dev_spec->has_dynamic_choices);
    if (dev_spec != nullptr)
    {
        RegisterDynamicChoices("audio.device", []() -> std::vector<DynamicChoice>
                               { return {{"", "Default"}, {"HDMI", "HDMI Output"}}; });
        const auto resolved = ResolveDynamicChoices(*dev_spec);
        CHECK(resolved.size() == 2U);
        CHECK(resolved[1].config_name == "HDMI" && resolved[1].label == "HDMI Output");
        RegisterDynamicChoices("audio.device", nullptr);
        CHECK(ResolveDynamicChoices(*dev_spec).empty());
    }
}

void TestOptions()
{
    CheckCommandLine();
    CheckSettingsFile();
    CheckCliOverridesAndConfigPath();
    CheckSearchOrder();
    CheckKeybindings();
    CheckStickAndTriggerRouting();
    CheckChordsAndLayers();
    CheckRouteAnchorsAndNeutrality();
    CheckWalkRouteHelper();
    CheckControlsDocMatchesRegistry();
    CheckLog();
    CheckDiscSentence();
    CheckSaveStateSlotsAndRewind();
#ifdef BOF3_WITH_SIM
    CheckSimSetupToml();
#endif
    CheckDecoupledHostLoopMetrics();
    CheckFrameClockCadenceAndPause();
    CheckMetricsRingAndFormatStack();
    CheckInputStepSummary();
    CheckDigestLogAndFnv();
#if BOF3_FEATURE_CHEATS
    CheckTurboConfirmAndClamp();
#endif
    CheckPresentLayout();
#if BOF3_FEATURE_CHEATS && BOF3_FEATURE_FAST_STORY && BOF3_FEATURE_REWIND &&                       \
    BOF3_FEATURE_FAST_FORWARD && BOF3_FEATURE_BATTLE_FAST_FORWARD && BOF3_FEATURE_HUD &&           \
    BOF3_FEATURE_INPUT_DISPLAY && BOF3_FEATURE_SCREENSHOT && BOF3_FEATURE_CRASH_RECORDER &&        \
    BOF3_FEATURE_CRASH_BACKUP && BOF3_FEATURE_AUTO_SAVE_AREA && BOF3_FEATURE_SKIP_LOGO &&          \
    BOF3_FEATURE_WIDESCREEN && BOF3_FEATURE_VIDEO_FILTERS && BOF3_FEATURE_TEXTURE_SCALE &&         \
    BOF3_FEATURE_AUDIO_FILTERS
    CheckPayForUseFeatures();
    CheckFeatureBehaviors();
#endif
    CheckAudioLowPass();
    CheckDynamicChoices();
}

int RunEngineTest()
{
    TestProgramImages();
    TestOptions();
    if (RunInputHotplugTest() != 0)
    {
        ++g_failures;
    }

    if (g_failures != 0)
    {
        return 1;
    }
    std::printf("core tests: all passed\n");
    return 0;
}

} // namespace engine::test

int main(int argc, char** argv)
{
    if (argc > 1 && std::string_view(argv[1]) == "--print-settings-doc")
    {
        std::fputs(engine::FormatSettingsTomlMarkdown().c_str(), stdout);
        return 0;
    }
    if (argc > 1 && std::string_view(argv[1]) == "--print-tiers-doc")
    {
        std::fputs(engine::FormatFeaturesMarkdown().c_str(), stdout);
        return 0;
    }
    return engine::test::RunEngineTest();
}
