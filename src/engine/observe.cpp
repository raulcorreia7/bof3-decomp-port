#include "observe.h"

#include "psx/psyq_ext.h"
#include "psx/video.h"

#include "audio_out.h"
#include "core/log.h"
#include "core/raii.h"
#include "engine/crash_reporter.h"
#include "engine/digest_log.h"
#include "engine/images.h"
#include "engine/options.h"
#include "engine/overlay_registry.h"
#include "platform/platform.h"
#include <SDL3/SDL_pixels.h>
#include <SDL3/SDL_stdinc.h>
#include <SDL3/SDL_surface.h>

#include <algorithm>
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
#include <utility>
#include <vector>

#define TOML_EXCEPTIONS 0
#include <toml++/toml.hpp>

namespace engine
{
namespace
{
constexpr std::size_t kLogTailLines = 20;
constexpr int kVramWidth = 1024;
constexpr int kBytesPerPixel = 3;
constexpr double kMsPerSecond = 1000.0;
constexpr double kP50 = 0.5;
constexpr double kP99 = 0.99;

SessionObserver* s_active_observer = nullptr;

template <typename Range, typename Fn> toml::array MapToTomlArray(const Range& range, Fn&& map)
{
    toml::array out;
    for (const auto& item : range)
    {
        out.push_back(map(item));
    }
    return out;
}

struct SurfaceDeleter
{
    void operator()(SDL_Surface* surface) const noexcept { SDL_DestroySurface(surface); }
};

using UniqueSurface = core::UniqueHandle<SDL_Surface, SurfaceDeleter>;

bool SavePng(const std::filesystem::path& path, core::UniqueMalloc<unsigned char> rgb, int width,
             int x, int y, int w, int h)
{
    unsigned char* origin =
        rgb.get() + ((static_cast<std::ptrdiff_t>(y) * width + x) * kBytesPerPixel);
    const UniqueSurface surface(
        SDL_CreateSurfaceFrom(w, h, SDL_PIXELFORMAT_RGB24, origin, width * kBytesPerPixel));
    return surface && SDL_SavePNG(surface.get(), path.string().c_str());
}

bool WriteVramPng(const std::filesystem::path& path)
{
    int width = 0;
    int height = 0;
    core::UniqueMalloc<unsigned char> rgb(psx::AllocVramDump(width, height));
    if (!rgb)
    {
        return false;
    }
    const int scale = std::max(1, width / kVramWidth);
    return SavePng(path, std::move(rgb), width, 0, 0, kVramWidth * scale, kVramWidth / 2 * scale);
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

std::string FormatActiveImages(const OverlayRegistry& registry)
{
    std::string active;
    for (const ProgramImage& image : registry.All())
    {
        if (!registry.IsInstalled(image))
        {
            continue;
        }
        if (!active.empty())
        {
            active += ", ";
        }
        active += image.name;
    }
    return active;
}

} // namespace

SessionObserver::~SessionObserver()
{
    if (s_active_observer == this)
    {
        s_active_observer = nullptr;
    }
}

SessionObserver* SessionObserver::Active() noexcept
{
    return s_active_observer;
}

void SessionObserver::WriteShot(std::int64_t frame)
{
    int width = 0;
    int height = 0;
    core::UniqueMalloc<unsigned char> rgb(psx::AllocCapturedCompositeFrame(width, height));
    const auto path = m_options->out_dir / ("shot-" + std::to_string(frame) + ".png");
    if (rgb && SavePng(path, std::move(rgb), width, 0, 0, width, height))
    {
        m_shots.push_back(path.string());
    }
}

std::vector<std::string> SessionObserver::LogTail() const
{
    std::deque<std::string> tail;
    std::ifstream in(m_log);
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

void SessionObserver::SetHangStack(std::span<const std::uintptr_t> stack)
{
    m_hang_stack.assign(stack.begin(), stack.end());
}

void SessionObserver::Start(const Options& options, std::span<const ProgramImage> images,
                            AudioRecorder* audio_out, DigestLogger* digest_log)
{
    s_active_observer = this;
    m_options = &options;
    m_images = images;
    m_audio_out = audio_out;
    m_digest_log = digest_log;
    m_installed.assign(images.size(), false);
    m_hang_stack.clear();
    core::RecordObservedThread();
    if (options.headless)
    {
        SDL_setenv_unsafe("SDL_VIDEO_DRIVER", "offscreen", 1);
    }
    if (options.out_dir.empty())
    {
        return;
    }

    std::error_code ec;
    std::filesystem::create_directories(options.out_dir, ec);
    m_log = options.out_dir / "log.txt";
    const std::ofstream truncate(m_log, std::ios::trunc);
    if (std::freopen(m_log.string().c_str(), "a", stdout) == nullptr ||
        std::freopen(m_log.string().c_str(), "a", stderr) == nullptr)
    {
        m_log.clear();
    }
    std::setvbuf(stdout, nullptr, _IOLBF, 0);
    std::setvbuf(stderr, nullptr, _IOLBF, 0);
}

void SessionObserver::OnFrame()
{
    const std::int64_t frame = ++m_frame;
    const std::clock_t now = std::clock();
    if (m_last_clock != 0)
    {
        m_frame_cpu_ms.push_back(static_cast<double>(now - m_last_clock) * kMsPerSecond /
                                 CLOCKS_PER_SEC);
    }
    m_last_clock = now;

    if (m_options == nullptr)
    {
        return;
    }
    const Options& options = *m_options;
    if (std::ranges::find(options.shots, frame) != options.shots.end())
    {
        WriteShot(frame);
    }
    if (options.frames > 0 && frame >= options.frames)
    {
        if (options.until_image.empty())
        {
            Finish(kObserveReached, "frames reached");
        }
        Finish(kObserveTimeout, "timeout before the --until image installed");
    }
}

void SessionObserver::OnImagesChanged(const OverlayRegistry& registry)
{
    m_registry = &registry;
    const auto images = registry.All();
    if (m_installed.size() != images.size())
    {
        m_installed.assign(images.size(), false);
    }
    for (std::size_t i = 0; i < images.size(); ++i)
    {
        const ProgramImage& image = images[i];
        const bool now = registry.IsInstalled(image);
        if (now && !m_installed[i])
        {
            m_loaded.push_back({m_frame.load(), image.name});
            if (m_options != nullptr && m_options->until_image == image.name)
            {
                m_installed[i] = now;
                Finish(kObserveReached, "the --until image installed");
            }
        }
        m_installed[i] = now;
    }
    if (CCrashReporter* recorder = CCrashReporter::Active())
    {
        recorder->SetLoadedImages(FormatActiveImages(registry));
    }
}

void SessionObserver::WriteReportJson(int status, const char* reason) const
{
    const Options& options = *m_options;
    const auto missing = m_registry != nullptr ? m_registry->MissingBodies().size() : 0;
    const std::int64_t low_read_sites = 0;
    toml::array low_reads{};
    const auto id = [](const std::string& s) { return s; };
    const toml::table report{
        {"schema", 1},
        {"status", status},
        {"reason", reason},
        {"frames", m_frame.load()},
        {"seed", static_cast<std::int64_t>(options.soak_seed)},
        {"images", MapToTomlArray(m_loaded, [](const LoadedImage& x)
                                  { return toml::table{{"frame", x.frame}, {"image", x.image}}; })},
        {"counts", toml::table{{"no_native", static_cast<std::int64_t>(missing)},
                               {"low_read_sites", low_read_sites}}},
        {"low_reads", std::move(low_reads)},
        {"stubs", MapToTomlArray(psx::StubHits(),
                                 [](const psx::StubHit& s)
                                 {
                                     return toml::table{
                                         {"name", s.name},
                                         {"calls", static_cast<std::int64_t>(s.calls)}};
                                 })},
        {"frame_cpu_ms", toml::table{{"p50", Percentile(m_frame_cpu_ms, kP50)},
                                     {"p99", Percentile(m_frame_cpu_ms, kP99)}}},
        {"stack",
         MapToTomlArray(m_hang_stack, [](std::uintptr_t a) { return std::format("0x{:08X}", a); })},
        {"log_tail", MapToTomlArray(LogTail(), id)},
        {"artifacts", toml::table{{"log", m_log.string()},
                                  {"vram", m_vram},
                                  {"shots", MapToTomlArray(m_shots, id)}}},
    };
    std::ofstream out(options.report);
    out << toml::json_formatter{report} << "\n";
}

void SessionObserver::WriteReport(int status, const char* reason)
{
    if (m_options == nullptr || m_options->report.empty() || m_finishing.exchange(true))
    {
        return;
    }
    if (m_options->vram_dump)
    {
        const auto path = m_options->out_dir / "vram.png";
        if (WriteVramPng(path))
        {
            m_vram = path.string();
        }
    }
    std::fflush(nullptr);
    WriteReportJson(status, reason);
}

void SessionObserver::Finish(int status, const char* reason)
{
    core::Log::Info("game", "{} after {} frames", reason, m_frame.load());
    if (CCrashReporter* recorder = CCrashReporter::Active())
    {
        recorder->Stop();
    }
    psx::ReportStubs();
    WriteReport(status, reason);
    if (m_audio_out != nullptr)
    {
        m_audio_out->Close();
    }
    if (m_digest_log != nullptr)
    {
        m_digest_log->Close();
    }
    std::fflush(nullptr);
    std::_Exit(status);
}

void ObserveImagesChanged(const OverlayRegistry& registry)
{
    if (SessionObserver* observer = SessionObserver::Active())
    {
        observer->OnImagesChanged(registry);
    }
}

void ObserveFinish(int status, const char* reason)
{
    if (SessionObserver* observer = SessionObserver::Active())
    {
        observer->Finish(status, reason);
    }
    std::fflush(nullptr);
    std::_Exit(status);
}

} // namespace engine
