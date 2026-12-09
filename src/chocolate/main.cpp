#include "game/game.h"
#include "psx/cd.h"
#include "psx/disc.h"
#include "psx/memcard.h"

#include "chocolate/config.h"
#include "chocolate/input.h"
#include "core/clock.h"
#include "core/fs.h"
#include "core/log.h"
#include "core/raii.h"
#include "frontend/audio_out.h"
#include "frontend/digest_log.h"
#include "frontend/host.h"
#include "frontend/video_sdl3.h"
#include "machine/game.h"
#include "machine/machine.h"
#include "machine/overlay_registry.h"
#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_pixels.h>
#include <SDL3/SDL_stdinc.h>
#include <SDL3/SDL_surface.h>
#include <SDL3/SDL_timer.h>

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <format>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace chocolate
{
namespace
{

constexpr int kUsageExitCode = 2;
constexpr int kRgb24BytesPerPixel = 3;
constexpr std::int64_t kDisplayOffDebounce = 2;
constexpr std::int64_t kMaxIdleSleepNs = 4'000'000;
constexpr std::int64_t kMinSleepNs = 500'000;
constexpr std::string_view kImagePrefix = "image:";
constexpr std::string_view kDisplayPrefix = "display:";

struct SDLFreeDeleter
{
    void operator()(void* ptr) const noexcept { SDL_free(ptr); }
};

struct SurfaceDeleter
{
    void operator()(SDL_Surface* surface) const noexcept { SDL_DestroySurface(surface); }
};

using UniqueSurface = core::UniqueHandle<SDL_Surface, SurfaceDeleter>;

std::filesystem::path ExecutableDir()
{
    const char* base = SDL_GetBasePath();
    return base != nullptr ? std::filesystem::path(base) : std::filesystem::path{};
}

std::filesystem::path ConfigDir(std::string_view config_name, const std::filesystem::path& exe_dir)
{
    std::error_code ec;
    if (!exe_dir.empty() &&
        (std::filesystem::exists(exe_dir / "portable.txt", ec) ||
         std::filesystem::exists(exe_dir / "chocolate.cfg", ec) ||
         std::filesystem::exists(exe_dir / std::format("{}.toml", config_name), ec)))
    {
        return exe_dir;
    }
    const std::string pref_app = std::format("{}-port", config_name);
    const core::UniqueHandle<char, SDLFreeDeleter> pref(SDL_GetPrefPath("", pref_app.c_str()));
    return pref ? std::filesystem::path(pref.get()) : std::filesystem::path{};
}

void LoadPlainConfigFile(const Options& opt, const std::filesystem::path& exe_dir,
                         const std::filesystem::path& config_dir, Config& cfg)
{
    std::filesystem::path path = opt.config;
    std::error_code ec;
    if (path.empty() && !exe_dir.empty() &&
        std::filesystem::is_regular_file(exe_dir / "chocolate.cfg", ec))
    {
        path = exe_dir / "chocolate.cfg";
    }
    else if (path.empty() && !config_dir.empty() &&
             std::filesystem::is_regular_file(config_dir / "chocolate.cfg", ec))
    {
        path = config_dir / "chocolate.cfg";
    }
    if (path.empty())
    {
        return;
    }
    if (const auto bytes = core::ReadFileBytes(path))
    {
        ParsePlainConfig({reinterpret_cast<const char*>(bytes->data()), bytes->size()}, cfg);
    }
}

bool VerifyDisc(psx::IDiscSource& disc, const engine::Game& game)
{
    const auto sys = disc.ReadFile("SYSTEM.CNF");
    if (!sys)
    {
        core::Log::Error("disc", "SYSTEM.CNF is missing on \"{}\"", disc.Describe());
        return false;
    }
    const auto serial =
        psx::SerialInSystemCnf({reinterpret_cast<const char*>(sys->data()), sys->size()});
    if (serial != game.serial)
    {
        core::Log::Error("disc", "expected serial {} on \"{}\"", game.serial, disc.Describe());
        return false;
    }
    if (!disc.Find(game.boot_exe))
    {
        core::Log::Error("disc", "{} is missing on \"{}\"", game.boot_exe, disc.Describe());
        return false;
    }
    return true;
}

void ApplyFaithfulVideoSettings(bool headless, bool fullscreen, bool integer_scale,
                                std::string_view title)
{
    psx::SetHeadlessMode(headless);
    const std::string win_title = std::format("{} (Chocolate)", title);
    psx::SetWindowTitle(win_title.c_str());
    psx::SetInternalResolution(1U);
    psx::SetAspectMode(
        static_cast<int>(integer_scale ? psx::AspectMode::Integer : psx::AspectMode::FourThree));
    psx::SetPresentLinearFilter(false);
    psx::SetPresentShader(0);
    psx::SetDitherMode(0);
    psx::SetColor24Bit(false);
    psx::SetTexture3DFilter(0);
    psx::SetFlashReduction(false);
    psx::SetVsyncMode(headless ? psx::kVsyncLimitless : psx::kVsyncAuto);
    psx::SetFastCdLoad(false);
    if (!headless && fullscreen)
    {
        psx::SetFullscreen(true);
    }
}

bool WriteShotPng(const std::filesystem::path& out_dir, std::int64_t vblank)
{
    int width = 0;
    int height = 0;
    const core::UniqueMalloc<unsigned char> rgb(psx::AllocCapturedFrame(width, height));
    if (!rgb || width <= 0 || height <= 0)
    {
        return false;
    }
    std::error_code ec;
    const std::filesystem::path dir = out_dir.empty() ? std::filesystem::path(".") : out_dir;
    std::filesystem::create_directories(dir, ec);
    const std::filesystem::path path = dir / std::format("shot-{}.png", vblank);
    const UniqueSurface surface(SDL_CreateSurfaceFrom(width, height, SDL_PIXELFORMAT_RGB24,
                                                      rgb.get(), width * kRgb24BytesPerPixel));
    if (!surface || !SDL_SavePNG(surface.get(), path.string().c_str()))
    {
        core::Log::Error("video", "cannot write screenshot \"{}\"", path.string());
        return false;
    }
    core::Log::Info("video", "wrote {}x{} screenshot to \"{}\"", width, height, path.string());
    return true;
}

bool WriteVramPpm(const std::string& pattern, const VBlankAnchor& anchor)
{
    int width = 0;
    int height = 0;
    const core::UniqueMalloc<unsigned char> rgb(psx::AllocVramDump(width, height));
    if (!rgb || width <= 0 || height <= 0)
    {
        return false;
    }
    std::string path = pattern;
    if (const std::size_t slot = path.find("{}"); slot != std::string::npos)
    {
        std::string label = anchor.event.empty()
                                ? std::to_string(anchor.offset)
                                : std::format("{}+{}", anchor.event, anchor.offset);
        std::ranges::replace(label, '/', '_');
        path.replace(slot, 2U, label);
    }
    const std::filesystem::path fs_path(path);
    if (const auto parent = fs_path.parent_path(); !parent.empty())
    {
        std::error_code ec;
        std::filesystem::create_directories(parent, ec);
    }
    const core::UniqueFile out = core::OpenFile(fs_path, "wb");
    if (!out)
    {
        core::Log::Error("video", "cannot write VRAM dump \"{}\"", path);
        return false;
    }
    const auto pixels = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
    std::fprintf(out.get(), "P6\n%d %d\n255\n", width, height);
    std::fwrite(rgb.get(), static_cast<std::size_t>(kRgb24BytesPerPixel), pixels, out.get());
    return true;
}

struct HeadlessTracker
{
    struct LoadedImage
    {
        std::int64_t vblank = 0;
        const char* name = nullptr;
    };

    std::int64_t current_vblank = 0;
    std::int64_t display_off_run = 0;
    std::vector<std::int64_t> display_edges;
    std::vector<bool> installed;
    std::vector<LoadedImage> loaded;
    std::vector<bool> shot_taken;
    std::vector<bool> dump_taken;
    bool dump_failed = false;

    void NoteDisplay(std::int64_t vblank, bool display_on)
    {
        current_vblank = vblank;
        if (display_on && display_off_run >= kDisplayOffDebounce)
        {
            display_edges.push_back(vblank);
        }
        display_off_run = display_on ? 0 : display_off_run + 1;
    }

    void OnImages(const engine::OverlayRegistry& registry)
    {
        const auto all = registry.All();
        if (installed.size() != all.size())
        {
            installed.assign(all.size(), false);
        }
        for (std::size_t i = 0; i < all.size(); ++i)
        {
            const bool now = registry.IsInstalled(all[i]);
            if (now && !installed[i])
            {
                loaded.push_back({current_vblank + 1, all[i].name});
            }
            installed[i] = now;
        }
    }

    [[nodiscard]] std::optional<std::int64_t> EventVBlank(std::string_view event) const noexcept
    {
        if (event.empty())
        {
            return 0;
        }
        if (event.starts_with(kImagePrefix))
        {
            const std::string_view name = event.substr(kImagePrefix.size());
            const auto it = std::ranges::find_if(loaded, [name](const LoadedImage& x)
                                                 { return name == x.name; });
            return it == loaded.end() ? std::nullopt : std::optional(it->vblank);
        }
        if (!event.starts_with(kDisplayPrefix))
        {
            return std::nullopt;
        }
        std::size_t nth = 0U;
        const std::string_view digits = event.substr(kDisplayPrefix.size());
        const auto [end, ec] = std::from_chars(digits.data(), digits.data() + digits.size(), nth);
        if (ec != std::errc{} || end != digits.data() + digits.size() || nth == 0U ||
            nth > display_edges.size())
        {
            return std::nullopt;
        }
        return display_edges[nth - 1U];
    }
};

HeadlessTracker* s_tracker = nullptr;

void OnImagesCallback(const engine::OverlayRegistry& registry)
{
    if (s_tracker != nullptr)
    {
        s_tracker->OnImages(registry);
    }
}

std::optional<std::int64_t> LookupEvent(std::string_view event, void* ctx)
{
    const auto* tracker = static_cast<const HeadlessTracker*>(ctx);
    return tracker != nullptr ? tracker->EventVBlank(event) : std::nullopt;
}

void CaptureDueShots(const Options& opt, HeadlessTracker& tracker, std::int64_t vblank)
{
    tracker.shot_taken.resize(opt.shots.size(), false);
    for (std::size_t i = 0; i < opt.shots.size(); ++i)
    {
        const auto base = tracker.EventVBlank(opt.shots[i].event);
        if (!tracker.shot_taken[i] && base && vblank >= *base + opt.shots[i].offset)
        {
            tracker.shot_taken[i] = true;
            (void)WriteShotPng(opt.out_dir, vblank);
        }
    }
}

void CaptureDueVramDumps(const Options& opt, HeadlessTracker& tracker, std::int64_t vblank)
{
    tracker.dump_taken.resize(opt.dump_at.size(), false);
    for (std::size_t i = 0; i < opt.dump_at.size(); ++i)
    {
        const auto base = tracker.EventVBlank(opt.dump_at[i].event);
        if (!tracker.dump_taken[i] && base && vblank >= *base + opt.dump_at[i].offset)
        {
            tracker.dump_taken[i] = true;
            tracker.dump_failed =
                !WriteVramPpm(opt.dump_path, opt.dump_at[i]) || tracker.dump_failed;
        }
    }
}

bool ProcessHeadlessOutputs(const Options& opt, HeadlessTracker& tracker, std::int64_t vblank)
{
    CaptureDueShots(opt, tracker, vblank);
    CaptureDueVramDumps(opt, tracker, vblank);
    if (!opt.dump_at.empty() && opt.frames <= 0 &&
        std::ranges::all_of(tracker.dump_taken, [](bool done) { return done; }))
    {
        return false;
    }
    return opt.frames <= 0 || vblank < opt.frames;
}

bool LoadHeadlessScript(const Options& opt, InputScript& script)
{
    if (opt.input_script.empty())
    {
        return true;
    }
    const auto bytes = core::ReadFileBytes(opt.input_script);
    if (!bytes ||
        !ParseInputScript({reinterpret_cast<const char*>(bytes->data()), bytes->size()}, script))
    {
        core::Log::Error("input", "cannot read input script \"{}\"", opt.input_script.string());
        return false;
    }
    return true;
}

int RunHeadless(const Options& opt, engine::Machine& machine, psx::CSDL3Video& video)
{
    InputScript script;
    if (!LoadHeadlessScript(opt, script))
    {
        return kUsageExitCode;
    }
    psx::DigestLogger digest;
    if (!opt.digest_log.empty() && !digest.Open(opt.digest_log))
    {
        return 1;
    }
    HeadlessTracker tracker;
    s_tracker = &tracker;
    auto clear_tracker = core::MakeScopeExit([] { s_tracker = nullptr; });
    machine.SetOnImagesChanged(&OnImagesCallback);
    tracker.OnImages(machine.Images());

    std::int64_t vblank = 0;
    while (!psx::QuitRequested())
    {
        const std::uint16_t pad =
            script.actions.empty() ? 0U : SampleInputScript(script, vblank, &LookupEvent, &tracker);
        const engine::VBlankStep step = machine.RunVBlank({.port1 = pad});
        if (!step.running)
        {
            break;
        }
        vblank = static_cast<std::int64_t>(step.vsync);
        digest.RecordVBlank(step.vsync, machine.Audio());
        tracker.NoteDisplay(vblank, machine.Frame().display_on);
        const bool keep_going = ProcessHeadlessOutputs(opt, tracker, vblank);
        video.Present(true);
        if (!keep_going)
        {
            break;
        }
    }
    digest.Close();
    return tracker.dump_failed ? 1 : 0;
}

bool StepWindowedVBlanks(std::uint32_t vblanks, std::int64_t max_frames, ChocolateInput& input,
                         engine::Machine& machine, psx::AudioOut& audio)
{
    for (std::uint32_t i = 0; i < vblanks; ++i)
    {
        const engine::VBlankStep step = machine.RunVBlank({.port1 = input.PollPort1()});
        if (!step.running)
        {
            return false;
        }
        audio.PushVBlank(machine.Audio());
        if (max_frames > 0 && std::cmp_greater_equal(step.vsync, max_frames))
        {
            return false;
        }
    }
    return true;
}

void HandleWindowedEvents(ChocolateInput& input, bool initial_integer)
{
    psx::PollHostEvents();
    psx::ApplyPendingHostFullscreen();
    bool integer_scale = initial_integer;
    if (input.ConsumeScaleToggle(integer_scale))
    {
        psx::SetAspectMode(static_cast<int>(integer_scale ? psx::AspectMode::Integer
                                                          : psx::AspectMode::FourThree));
    }
}

int RunWindowed(const Options& opt, const Config& cfg, const engine::Game& game,
                engine::Machine& machine, psx::CSDL3Video& video)
{
    const bool initial_integer = opt.integer_scale_given ? opt.integer_scale : cfg.integer_scale;
    ChocolateInput input;
    input.Open(initial_integer);
    auto close_input = core::MakeScopeExit([&input] { input.Close(); });

    psx::AudioOut audio;
    audio.SetVolume(cfg.volume);
    audio.SetMuted(cfg.muted);
    audio.SetOutputMuted(opt.mute_audio);
    (void)audio.Open();
    auto close_audio = core::MakeScopeExit([&audio] { audio.Close(); });

    core::FrameClock clock(game.is_pal ? core::VideoStandard::Pal : core::VideoStandard::Ntsc);
    std::uint64_t prev_ns = SDL_GetTicksNS();

    while (!psx::QuitRequested())
    {
        HandleWindowedEvents(input, initial_integer);
        if (psx::IsHostInBackground())
        {
            SDL_DelayNS(static_cast<Uint64>(kMaxIdleSleepNs));
            prev_ns = SDL_GetTicksNS();
            clock.Reset();
            continue;
        }
        const std::uint64_t now_ns = SDL_GetTicksNS();
        const core::StepPlan plan = clock.Advance(static_cast<std::int64_t>(now_ns - prev_ns));
        prev_ns = now_ns;
        if (plan.vblanks == 0U)
        {
            if (plan.time_to_next_tick_ns > kMinSleepNs)
            {
                SDL_DelayNS(
                    static_cast<Uint64>(std::min(plan.time_to_next_tick_ns, kMaxIdleSleepNs)));
            }
            continue;
        }
        const bool running = StepWindowedVBlanks(plan.vblanks, opt.frames, input, machine, audio);
        video.Present(true);
        if (!running)
        {
            break;
        }
    }
    return 0;
}

std::unique_ptr<psx::IDiscSource> OpenVerifiedDisc(const Options& opt, const Config& cfg,
                                                   const std::filesystem::path& exe_dir,
                                                   const std::filesystem::path& config_dir,
                                                   const engine::Game& game)
{
    std::error_code cwd_ec;
    const auto candidates =
        DiscCandidates(opt, cfg, exe_dir, config_dir, std::filesystem::current_path(cwd_ec));
    auto disc = psx::LocateDisc(candidates, game.boot_exe);
    if (!disc || !VerifyDisc(*disc, game))
    {
        core::Log::Error("disc", "no valid {} ({}) disc found; pass --disc <path>", game.title,
                         game.serial);
        return nullptr;
    }
    return disc;
}

int RunApp(int argc, char** argv)
{
    const Options opt = ParseOptions(argc, argv);
    if (opt.help)
    {
        const std::string_view exe = argc > 0 ? std::string_view(argv[0]) : "bof3-chocolate";
        std::fputs(HelpText(exe).c_str(), stdout);
        return 0;
    }
    if (opt.headless)
    {
        SDL_setenv_unsafe("SDL_VIDEO_DRIVER", "offscreen", 1);
    }

    const engine::Game& game = bof3::GameDescriptor();
    const std::filesystem::path exe_dir = ExecutableDir();
    const std::filesystem::path config_dir = ConfigDir(game.config_name, exe_dir);
    Config cfg;
    LoadPlainConfigFile(opt, exe_dir, config_dir, cfg);

    const auto disc = OpenVerifiedDisc(opt, cfg, exe_dir, config_dir, game);
    if (!disc)
    {
        return kUsageExitCode;
    }

    const std::filesystem::path save_dir =
        !cfg.save_dir.empty() ? cfg.save_dir : psx::ResolveSaveDir(config_dir, opt.headless);
    const bool fullscreen = opt.fullscreen_given ? opt.fullscreen : cfg.fullscreen;
    const bool integer_scale = opt.integer_scale_given ? opt.integer_scale : cfg.integer_scale;
    ApplyFaithfulVideoSettings(opt.headless, fullscreen, integer_scale, game.title);

    psx::CSDL3Video& video = psx::DefaultVideo();
    auto machine = engine::Machine::Create(*disc, game, video);
    if (!machine)
    {
        core::Log::Error("game", "failed to start machine");
        psx::ShutdownPlatform();
        return 1;
    }
    psx::ConfigureMemCards(save_dir);

    const int status = opt.headless ? RunHeadless(opt, *machine, video)
                                    : RunWindowed(opt, cfg, game, *machine, video);
    machine.reset();
    psx::ShutdownPlatform();
    core::Log::Close();
    return status;
}

} // namespace
} // namespace chocolate

int main(int argc, char** argv)
{
    return chocolate::RunApp(argc, argv);
}
