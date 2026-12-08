#include "observe.h"

#include "psx/backend.h"
#include "psx/psyq_ext.h"

#include "audio_out.h"
#include "core/log.h"
#include "core/platform.h"
#include "engine/images.h"
#include "engine/options.h"
#include "engine/overlay_registry.h"
#if CORE_PTR32
#include "engine/call_redirect.h"
#endif

#include <SDL3/SDL_pixels.h>
#include <SDL3/SDL_stdinc.h>
#include <SDL3/SDL_surface.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <deque>
#include <filesystem>
#include <format>
#include <fstream>
#include <ios>
#include <span>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#define TOML_EXCEPTIONS 0
#include <toml++/toml.hpp>

namespace engine
{
namespace
{
constexpr int kHangSeconds = 20;
constexpr std::size_t kLogTailLines = 20;
constexpr int kVramWidth = 1024;
constexpr int kBytesPerPixel = 3;
constexpr double kMsPerSecond = 1000.0;
constexpr double kP50 = 0.5;
constexpr double kP99 = 0.99;

struct LoadedImage
{
    long frame;
    const char* image;
};

struct ObserveState
{
    const Options* options = nullptr;
    std::span<const ProgramImage> images;
    const OverlayRegistry* registry = nullptr;
    std::vector<bool> installed;
    std::vector<LoadedImage> loaded;
    std::atomic<long> frame{0};
    std::clock_t last_clock = 0;
    std::vector<double> frame_cpu_ms;
    std::vector<std::string> shots;
    std::filesystem::path log;
    std::string vram;
    std::vector<std::uintptr_t> hang_stack;
    std::atomic<bool> finishing{false};
};

ObserveState s_observe;

template <typename Range, typename Fn> toml::array MapToTomlArray(const Range& range, Fn&& map)
{
    toml::array out;
    for (const auto& item : range)
    {
        out.push_back(map(item));
    }
    return out;
}

bool SavePng(const std::filesystem::path& path, unsigned char* rgb, int width, int x, int y, int w,
             int h)
{
    unsigned char* origin = rgb + ((static_cast<std::ptrdiff_t>(y) * width + x) * kBytesPerPixel);
    SDL_Surface* surface =
        SDL_CreateSurfaceFrom(w, h, SDL_PIXELFORMAT_RGB24, origin, width * kBytesPerPixel);
    const bool ok = surface != nullptr && SDL_SavePNG(surface, path.string().c_str());
    SDL_DestroySurface(surface);
    std::free(rgb);
    return ok;
}

bool WriteVramPng(const std::filesystem::path& path)
{
    int width = 0;
    int height = 0;
    unsigned char* rgb = psx::AllocVramDump(width, height);
    if (rgb == nullptr)
    {
        return false;
    }
    const int scale = std::max(1, width / kVramWidth);
    return SavePng(path, rgb, width, 0, 0, kVramWidth * scale, kVramWidth / 2 * scale);
}

void WriteShot(long frame)
{
    int width = 0;
    int height = 0;
    unsigned char* rgb = psx::AllocCapturedFrame(width, height);
    const auto path = s_observe.options->out_dir / ("shot-" + std::to_string(frame) + ".png");
    if (rgb != nullptr && SavePng(path, rgb, width, 0, 0, width, height))
    {
        s_observe.shots.push_back(path.string());
    }
}

std::vector<std::string> LogTail()
{
    std::deque<std::string> tail;
    std::ifstream in(s_observe.log);
    for (std::string line; std::getline(in, line);)
    {
        tail.push_back(std::move(line));
        if (tail.size() > kLogTailLines)
        {
            tail.pop_front();
        }
    }
    return {tail.begin(), tail.end()};
}

#if CORE_PTR32
const char* NativeFunctionAt(std::uint32_t host_pc)
{
    const char* name = "?";
    std::uint32_t best = 0;
    for (const ProgramImage& image : s_observe.images)
    {
        for (const ImageFunction& function : image.functions)
        {
            const auto native =
                static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(function.native));
            if (function.HasBody() && native <= host_pc && native > best)
            {
                best = native;
                name = function.name;
            }
        }
    }
    return name;
}
#endif

toml::array LowReadsHit()
{
#if CORE_PTR32
    return MapToTomlArray(LowReads(),
                          [](const LowRead& site)
                          {
                              return toml::table{{"function", NativeFunctionAt(site.host_pc)},
                                                 {"host_pc", std::format("0x{:08X}", site.host_pc)},
                                                 {"address", std::format("0x{:08X}", site.address)},
                                                 {"hits", static_cast<std::int64_t>(site.hits)}};
                          });
#else
    return {};
#endif
}

double Percentile(std::vector<double> samples, double p)
{
    if (samples.empty())
    {
        return 0;
    }
    const auto at = static_cast<std::size_t>(p * static_cast<double>(samples.size() - 1));
    std::ranges::nth_element(samples, samples.begin() + static_cast<std::ptrdiff_t>(at));
    return samples[at];
}

void Watchdog()
{
    long seen = -1;
    int still = 0;
    for (;;)
    {
        std::this_thread::sleep_for(std::chrono::seconds(1));
        const long now = s_observe.frame.load();
        still = (now == seen) ? still + 1 : 0;
        seen = now;
        if (still >= kHangSeconds)
        {
            const auto frames = core::SampleObservedThreadStack();
            s_observe.hang_stack.assign(frames.begin(), frames.end());
            ObserveFinish(kObserveTimeout, "hang: no frame for 20 s");
        }
    }
}

toml::table BuildReportTable(int status, const char* reason)
{
    const Options& options = *s_observe.options;
    const auto missing =
        s_observe.registry != nullptr ? s_observe.registry->MissingBodies().size() : 0;
#if CORE_PTR32
    const auto low_read_sites = static_cast<std::int64_t>(LowReads().size());
#else
    const std::int64_t low_read_sites = 0;
#endif
    const auto to_string = [](const std::string& line) { return line; };
    return toml::table{
        {"schema", 1},
        {"status", status},
        {"reason", reason},
        {"frames", s_observe.frame.load()},
        {"seed", static_cast<std::int64_t>(options.soak_seed)},
        {"images",
         MapToTomlArray(s_observe.loaded, [](const LoadedImage& item)
                        { return toml::table{{"frame", item.frame}, {"image", item.image}}; })},
        {"counts", toml::table{{"no_native", static_cast<std::int64_t>(missing)},
                               {"low_read_sites", low_read_sites}}},
        {"low_reads", LowReadsHit()},
        {"stubs", MapToTomlArray(psx::StubHits(),
                                 [](const psx::StubHit& stub)
                                 {
                                     return toml::table{
                                         {"name", stub.name},
                                         {"calls", static_cast<std::int64_t>(stub.calls)}};
                                 })},
        {"frame_cpu_ms", toml::table{{"p50", Percentile(s_observe.frame_cpu_ms, kP50)},
                                     {"p99", Percentile(s_observe.frame_cpu_ms, kP99)}}},
        {"stack", MapToTomlArray(s_observe.hang_stack, [](std::uintptr_t addr)
                                 { return std::format("0x{:08X}", addr); })},
        {"log_tail", MapToTomlArray(LogTail(), to_string)},
        {"artifacts", toml::table{{"log", s_observe.log.string()},
                                  {"vram", s_observe.vram},
                                  {"shots", MapToTomlArray(s_observe.shots, to_string)}}},
    };
}

}

void ObserveStart(const Options& options, std::span<const ProgramImage> images)
{
    s_observe.options = &options;
    s_observe.images = images;
    s_observe.installed.assign(images.size(), false);
    s_observe.hang_stack.clear();
    core::RecordObservedThread();
    if (options.headless)
    {
        SDL_setenv_unsafe("SDL_VIDEO_DRIVER", "offscreen", 1);
        SDL_setenv_unsafe("SDL_AUDIO_DRIVER", "dummy", 1);
    }
    if (options.out_dir.empty())
    {
        return;
    }

    std::error_code ec;
    std::filesystem::create_directories(options.out_dir, ec);
    s_observe.log = options.out_dir / "log.txt";
    const std::ofstream truncate(s_observe.log, std::ios::trunc);
    if (std::freopen(s_observe.log.string().c_str(), "a", stdout) == nullptr ||
        std::freopen(s_observe.log.string().c_str(), "a", stderr) == nullptr)
    {
        s_observe.log.clear();
    }
    std::setvbuf(stdout, nullptr, _IOLBF, 0);
    std::thread(Watchdog).detach();
}

void ObserveOnFrame()
{
    const long frame = ++s_observe.frame;
    const std::clock_t now = std::clock();
    if (s_observe.last_clock != 0)
    {
        s_observe.frame_cpu_ms.push_back(static_cast<double>(now - s_observe.last_clock) *
                                         kMsPerSecond / CLOCKS_PER_SEC);
    }
    s_observe.last_clock = now;

    const Options& options = *s_observe.options;
    if (std::ranges::find(options.shots, frame) != options.shots.end())
    {
        WriteShot(frame);
    }
    if (options.frames > 0 && frame >= options.frames)
    {
        if (options.until_image.empty())
        {
            ObserveFinish(kObserveReached, "frames reached");
        }
        ObserveFinish(kObserveTimeout, "timeout before the --until image installed");
    }
}

void ObserveImagesChanged(const OverlayRegistry& registry)
{
    s_observe.registry = &registry;
    const auto images = registry.All();
    if (s_observe.installed.size() != images.size())
    {
        s_observe.installed.assign(images.size(), false);
    }
    for (std::size_t i = 0; i < images.size(); ++i)
    {
        const ProgramImage& image = images[i];
        const bool now = registry.IsInstalled(image);
        if (now && !s_observe.installed[i])
        {
            s_observe.loaded.push_back({s_observe.frame.load(), image.name});
            if (s_observe.options != nullptr && s_observe.options->until_image == image.name)
            {
                s_observe.installed[i] = now;
                ObserveFinish(kObserveReached, "the --until image installed");
            }
        }
        s_observe.installed[i] = now;
    }
}

void ObserveWriteReport(int status, const char* reason)
{
    if (s_observe.options == nullptr || s_observe.options->report.empty() ||
        s_observe.finishing.exchange(true))
    {
        return;
    }
    const Options& options = *s_observe.options;
    if (options.vram_dump)
    {
        const auto path = options.out_dir / "vram.png";
        if (WriteVramPng(path))
        {
            s_observe.vram = path.string();
        }
    }
    std::fflush(nullptr);

    const toml::table report = BuildReportTable(status, reason);
    std::ofstream out(options.report);
    auto json = toml::json_formatter{report};
    out << json << "\n";
}

void ObserveFinish(int status, const char* reason)
{
    core::Log::Info("game", "{} after {} frames", reason, s_observe.frame.load());
    psx::ReportStubs();
    ObserveWriteReport(status, reason);
    CloseAudioOut();
    std::fflush(nullptr);
    std::_Exit(status);
}

}
