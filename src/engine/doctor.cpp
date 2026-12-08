#include "engine/doctor.h"

#include "psx/disc_source.h"
#include "psx/memcard.h"
#include "psx/override_disc.h"

#include "core/platform.h"
#include "engine/disc_prompt.h"
#include "engine/game.h"
#include "engine/options.h"
#include <SDL3/SDL_audio.h>
#include <SDL3/SDL_gpu.h>
#include <SDL3/SDL_init.h>

#include <cstddef>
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

std::filesystem::path ResolveModsCandidate(const Options& options,
                                           const std::filesystem::path& settings_dir)
{
    if (!options.mods_dir.empty())
    {
        return options.mods_dir;
    }
    std::error_code ec;
    if (!options.disc.empty())
    {
        const std::filesystem::path disc_parent = std::filesystem::is_directory(options.disc, ec)
                                                      ? options.disc
                                                      : options.disc.parent_path();
        const std::filesystem::path beside_disc = disc_parent / "mods";
        if (std::filesystem::is_directory(beside_disc, ec))
        {
            return beside_disc;
        }
    }
    return settings_dir.empty() ? std::filesystem::path{} : settings_dir / "mods";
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
    const std::filesystem::path mods_dir = ResolveModsCandidate(options, settings_dir);
    const std::size_t mod_count = psx::CountModFiles(mods_dir);

    std::printf("%.*s (%.*s) Diagnostics\n", static_cast<int>(game.title.size()), game.title.data(),
                static_cast<int>(game.serial.size()), game.serial.data());
    std::printf("Platform:      %s %s (%s build)\n", PlatformName(), ArchName(), BuildTypeName());
    std::printf("SDL3 GPU:      %s\n", ProbeGpuDrivers().c_str());
    std::printf("Audio:         %s\n", ProbeAudioDevice().c_str());
    std::printf("Portable mode: %s\n", portable ? "enabled (portable.txt)" : "disabled");
    std::printf("Config path:   %s\n",
                config_path.empty() ? "(none)" : config_path.string().c_str());
    std::printf("Save dir:      %s\n",
                save_dir.empty() ? "(in-memory)" : save_dir.string().c_str());
    std::printf("Mods dir:      %s (%zu override file%s)\n",
                mods_dir.empty() ? "(none)" : mods_dir.string().c_str(), mod_count,
                mod_count == 1U ? "" : "s");
    PrintDiscStatus(options, settings, exe_dir, game);
    return 0;
}

} // namespace engine
