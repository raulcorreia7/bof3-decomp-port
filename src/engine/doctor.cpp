#include "engine/doctor.h"

#include "psx/disc_source.h"
#include "psx/memcard.h"

#include "engine/build_info.h"
#include "engine/crash_reporter.h"
#include "engine/game.h"
#include "engine/options.h"
#include "engine/overlay.h"
#include "platform/platform.h"
#include <SDL3/SDL_audio.h>
#include <SDL3/SDL_gpu.h>
#include <SDL3/SDL_init.h>

#include <cstdio>
#include <filesystem>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>

namespace engine
{
namespace
{

const char* PlatformName()
{
#if CORE_PLATFORM_WINDOWS
    return "Windows";
#elif CORE_PLATFORM_MACOS
    return "macOS";
#elif CORE_PLATFORM_LINUX
    return "Linux";
#else
    return "Unknown OS";
#endif
}

const char* ArchName()
{
#if CORE_ARCH_X64
    return "x86_64";
#elif CORE_ARCH_ARM64
    return "arm64";
#elif CORE_ARCH_X86
    return "x86";
#else
    return "unknown";
#endif
}

const char* BuildTypeName()
{
#if defined(NDEBUG)
    return "Release";
#else
    return "Debug";
#endif
}

std::string ProbeGpuDrivers()
{
    const int count = SDL_GetNumGPUDrivers();
    if (count <= 0)
    {
        return "none";
    }
    std::string out;
    for (int i = 0; i < count; ++i)
    {
        if (i > 0)
        {
            out += ", ";
        }
        const char* name = SDL_GetGPUDriver(i);
        out += name != nullptr ? name : "unknown";
    }
    return out;
}

std::string ProbeAudioDevice()
{
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO))
    {
        return "unavailable";
    }
    SDL_AudioSpec spec{};
    int sample_frames = 0;
    const bool ok =
        SDL_GetAudioDeviceFormat(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, &sample_frames);
    const char* name = SDL_GetAudioDeviceName(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK);
    std::string result =
        ok ? std::format("{} ({} Hz, {} ch, {} frames)", name != nullptr ? name : "default",
                         spec.freq, spec.channels, sample_frames)
           : "default device unavailable";
    SDL_QuitSubSystem(SDL_INIT_AUDIO);
    return result;
}

void PrintDiscStatus(const Options& options, const Settings& settings,
                     const std::filesystem::path& exe_dir, const Game& game)
{
    std::error_code cwd_ec;
    const auto candidates =
        DiscCandidates(options, settings, exe_dir, std::filesystem::current_path(cwd_ec));
    const auto disc = psx::LocateDisc(candidates, game.boot_exe);
    if (!disc)
    {
        std::printf("Disc:          not found (pass --disc <path> to verify)\n");
        return;
    }
    const auto sys = disc->ReadFile("SYSTEM.CNF");
    const auto serial =
        sys ? SerialInSystemCnf({reinterpret_cast<const char*>(sys->data()), sys->size()})
            : std::nullopt;
    const bool ok = (serial == game.serial) && disc->Find(game.boot_exe).has_value();
    std::printf("Disc:          %s [%s, serial %s]\n", disc->Describe().c_str(),
                ok ? "OK" : "MISMATCH", serial ? serial->c_str() : "unknown");
}

std::filesystem::path ResolveConfigPath(const Options& options,
                                        const std::filesystem::path& settings_dir,
                                        std::string_view config_name)
{
    if (!options.config.empty())
    {
        return options.config;
    }
    return settings_dir.empty() ? std::filesystem::path{}
                                : settings_dir / std::format("{}.toml", config_name);
}

std::filesystem::path ResolveDoctorCrashDir(const Options& options,
                                            const std::filesystem::path& settings_dir)
{
    if (!options.crash_dir.empty())
    {
        return options.crash_dir;
    }
    if (!settings_dir.empty())
    {
        return settings_dir / "crashes";
    }
    return {"crashes"};
}

} // namespace

int RunDoctor(const Options& options, const Game& game)
{
    const std::filesystem::path exe_dir = ExecutableDir();
    const bool portable = IsPortableMode();
    const std::filesystem::path settings_dir = SettingsDir(game.config_name);
    const std::filesystem::path config_path =
        ResolveConfigPath(options, settings_dir, game.config_name);
    const Settings settings = ReadSettings(config_path);
    const std::filesystem::path save_dir = psx::ResolveSaveDir(settings_dir, false);
    const BuildInfo& build = GetBuildInfo();
    const core::ProcessBinaryInfo bin_info = core::ReadProcessBinaryInfo();

    std::printf("%.*s (%.*s) Diagnostics\n", static_cast<int>(game.title.size()), game.title.data(),
                static_cast<int>(game.serial.size()), game.serial.data());
    std::printf("Build:         commit %s (%s, %s)\n", build.git_commit, build.build_type,
                build.compiler);
    if (!bin_info.build_id.empty())
    {
        std::printf("Build ID:      %s\n", bin_info.build_id.c_str());
    }
    std::printf("Platform:      %s %s (%s build)\n", PlatformName(), ArchName(), BuildTypeName());
    std::printf("SDL3 GPU:      %s\n", ProbeGpuDrivers().c_str());
    std::printf("Audio:         %s\n", ProbeAudioDevice().c_str());
    std::printf("Portable mode: %s\n", portable ? "enabled (portable.txt)" : "disabled");
    std::printf("Config path:   %s\n",
                config_path.empty() ? "(none)" : config_path.string().c_str());
    std::printf("Save dir:      %s\n",
                save_dir.empty() ? "(in-memory)" : save_dir.string().c_str());
    PrintDiscStatus(options, settings, exe_dir, game);
    const std::filesystem::path crash_dir = ResolveDoctorCrashDir(options, settings_dir);
    if (!bin_info.build_id.empty())
    {
        const std::size_t decoded = SymbolizePendingCrashBundles(
            crash_dir, bin_info.build_id, std::filesystem::path(bin_info.executable_path));
        if (decoded > 0U)
        {
            std::printf("Crash bundles: decoded %zu pending bundle(s) in %s\n", decoded,
                        crash_dir.string().c_str());
        }
    }
    return 0;
}

} // namespace engine
