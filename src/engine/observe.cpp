#include "observe.h"

#include "psx/psyq_ext.h"

#include "audio_out.h"
#include "core/fs.h"
#include "core/log.h"
#include "core/raii.h"
#include "engine/crash.h"
#include "engine/digest_log.h"
#include "engine/keybindings.h"
#include "engine/metrics.h"
#include "engine/options.h"
#include "frontend/host.h"
#include "frontend/video_sdl3.h"
#include "machine/images.h"
#include "machine/overlay_registry.h"
#include "platform/platform.h"
#include <SDL3/SDL_hints.h>
#include <SDL3/SDL_stdinc.h>

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <filesystem>
#include <format>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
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
constexpr std::int64_t kDisplayOffDebounce = 2;
constexpr std::string_view kImageEvent = "image:";
constexpr std::string_view kDisplayEvent = "display:";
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

bool WriteVramPng(const std::filesystem::path& path)
{
    int width = 0;
    int height = 0;
    const core::UniqueMalloc<unsigned char> rgb(psx::AllocVramDump(width, height));
    if (!rgb)
    {
        return false;
    }
    const int scale = std::max(1, width / kVramWidth);
    const std::span<const std::uint8_t> bytes(rgb.get(), static_cast<std::size_t>(width) *
                                                             static_cast<std::size_t>(height) *
                                                             kBytesPerPixel);
    return psx::SaveRgb24Png(path, bytes, width, 0, 0, kVramWidth * scale, kVramWidth / 2 * scale);
}

toml::table PercentileTable(const FrametimeRing& samples)
{
    return toml::table{{"p50", samples.Percentile(kP50)}, {"p99", samples.Percentile(kP99)}};
}

toml::table FrametimeTable(const FrametimeRing& wall_ms_per_frame,
                           const FrametimeRing& sim_ms_per_vblank,
                           const std::map<unsigned, std::int64_t>& vblanks_per_tick)
{
    toml::table histogram;
    for (const auto& [vblanks, ticks] : vblanks_per_tick)
    {
        histogram.insert(std::to_string(vblanks), ticks);
    }
    return toml::table{{"wall_ms_per_presented_frame", PercentileTable(wall_ms_per_frame)},
                       {"sim_ms_per_vblank", PercentileTable(sim_ms_per_vblank)},
                       {"vblanks_per_tick", std::move(histogram)}};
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

struct SessionObserver::FrametimeHistory
{
    double wall_since_present_ms = 0.0;
    FrametimeRing wall_ms_per_frame;
    FrametimeRing sim_ms_per_vblank;
    std::map<unsigned, std::int64_t> vblanks_per_tick;
};

namespace
{
toml::table BuildReportArtifacts(const std::string& log, const std::string& vram,
                                 const toml::array& shots)
{
    return toml::table{{"log", log}, {"vram", vram}, {"shots", shots}};
}
} // namespace

SessionObserver::SessionObserver() = default;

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

void SessionObserver::WriteShot(const VBlankAnchor& anchor, std::int64_t vblank)
{
    int width = 0;
    int height = 0;
    const core::UniqueMalloc<unsigned char> rgb(psx::AllocCapturedCompositeFrame(width, height));
    const auto path = m_options->out_dir / std::format("shot-{}.png", vblank);
    const std::size_t byte_count =
        rgb ? (static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * kBytesPerPixel)
            : 0U;
    if (rgb && psx::SaveRgb24Png(path, {rgb.get(), byte_count}, width, 0, 0, width, height))
    {
        m_shots.push_back({.at = anchor.event.empty()
                                     ? std::to_string(anchor.offset)
                                     : std::format("{}+{}", anchor.event, anchor.offset),
                           .vblank = vblank,
                           .path = path.string()});
    }
}

std::vector<std::string> SessionObserver::LogTail() const
{
    const auto bytes = core::ReadFileBytes(m_log);
    if (!bytes)
    {
        return {};
    }
    const std::string text(bytes->begin(), bytes->end());
    std::deque<std::string> tail;
    std::size_t pos = 0;
    while (pos < text.size())
    {
        const std::size_t end = text.find('\n', pos);
        std::string_view line = end == std::string::npos
                                    ? std::string_view(text).substr(pos)
                                    : std::string_view(text).substr(pos, end - pos);
        pos = end == std::string::npos ? text.size() : end + 1;
        if (!line.empty() && line.back() == '\r')
        {
            line.remove_suffix(1);
        }
        tail.emplace_back(line);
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
    m_frametime = !options.report.empty() ? std::make_unique<FrametimeHistory>() : nullptr;
    core::RecordObservedThread();
    if (options.headless)
    {
        SDL_setenv_unsafe(SDL_HINT_VIDEO_DRIVER, "offscreen", 1);
    }
    if (options.out_dir.empty())
    {
        return;
    }

    std::error_code ec;
    std::filesystem::create_directories(options.out_dir, ec);
    m_log = options.out_dir / "log.txt";
    (void)core::OpenFile(m_log, "wb");
    if (std::freopen(m_log.string().c_str(), "a", stdout) == nullptr ||
        std::freopen(m_log.string().c_str(), "a", stderr) == nullptr)
    {
        m_log.clear();
    }
    std::setvbuf(stdout, nullptr, _IOLBF, 0);
    std::setvbuf(stderr, nullptr, _IOLBF, 0);
}

void SessionObserver::OnVBlank(std::int64_t vblank, bool display_on)
{
    m_vblank = vblank;
    if (display_on && m_display_off_run >= kDisplayOffDebounce)
    {
        m_display_edges.push_back(vblank);
    }
    m_display_off_run = display_on ? 0 : m_display_off_run + 1;

    if (m_options == nullptr)
    {
        return;
    }
    const Options& options = *m_options;
    m_shot_taken.resize(options.shots.size(), false);
    for (std::size_t i = 0; i < options.shots.size(); ++i)
    {
        const VBlankAnchor& shot = options.shots[i];
        const std::optional<std::int64_t> base = EventVBlank(shot.event);
        if (!m_shot_taken[i] && base && vblank >= *base + shot.offset)
        {
            m_shot_taken[i] = true;
            WriteShot(shot, vblank);
        }
    }
    if (options.frames > 0 && vblank >= options.frames)
    {
        if (options.until_image.empty())
        {
            Finish(kObserveReached, "frames reached");
        }
        Finish(kObserveTimeout, "timeout before the --until image installed");
    }
}

void SessionObserver::OnTick(const FrameSample& sample, bool presented)
{
    if (m_frametime == nullptr || sample.vblanks == 0U)
    {
        return;
    }
    ++m_frametime->vblanks_per_tick[sample.vblanks];
    m_frametime->sim_ms_per_vblank.Push(sample.sim_ms / static_cast<double>(sample.vblanks));
    m_frametime->wall_since_present_ms += sample.total_ms;
    if (presented)
    {
        m_frametime->wall_ms_per_frame.Push(m_frametime->wall_since_present_ms);
        m_frametime->wall_since_present_ms = 0.0;
    }
}

std::optional<std::int64_t> SessionObserver::EventVBlank(std::string_view event) const
{
    if (event.empty())
    {
        return 0;
    }
    if (event.starts_with(kImageEvent))
    {
        const std::string_view name = event.substr(kImageEvent.size());
        const auto hit =
            std::ranges::find_if(m_loaded, [&](const LoadedImage& x) { return name == x.image; });
        return hit == m_loaded.end() ? std::nullopt : std::optional(hit->vblank);
    }
    std::size_t nth = 0;
    const std::string_view digits = event.substr(std::min(kDisplayEvent.size(), event.size()));
    const auto [end, error] = std::from_chars(digits.data(), digits.data() + digits.size(), nth);
    if (!event.starts_with(kDisplayEvent) || error != std::errc{} ||
        end != digits.data() + digits.size() || nth == 0 || nth > m_display_edges.size())
    {
        return std::nullopt;
    }
    return m_display_edges[nth - 1];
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
            m_loaded.push_back({m_vblank.load() + 1, image.name});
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
        {"vblanks", m_vblank.load()},
        {"seed", static_cast<std::int64_t>(options.soak_seed)},
        {"images",
         MapToTomlArray(m_loaded, [](const LoadedImage& x)
                        { return toml::table{{"vblank", x.vblank}, {"image", x.image}}; })},
        {"display_on", MapToTomlArray(m_display_edges, [](std::int64_t v) { return v; })},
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
        {"frametime", m_frametime != nullptr ? FrametimeTable(m_frametime->wall_ms_per_frame,
                                                              m_frametime->sim_ms_per_vblank,
                                                              m_frametime->vblanks_per_tick)
                                             : toml::table{}},
        {"stack",
         MapToTomlArray(m_hang_stack, [](std::uintptr_t a) { return std::format("0x{:08X}", a); })},
        {"log_tail", MapToTomlArray(LogTail(), id)},
        {"artifacts",
         BuildReportArtifacts(
             m_log.string(), m_vram,
             MapToTomlArray(
                 m_shots, [](const Shot& s)
                 { return toml::table{{"at", s.at}, {"vblank", s.vblank}, {"path", s.path}}; }))},
    };
    std::ostringstream oss;
    oss << toml::json_formatter{report} << "\n";
    const std::string json = oss.str();
    if (const core::UniqueFile out = core::OpenFile(options.report, "wb"))
    {
        (void)std::fwrite(json.data(), 1U, json.size(), out.get());
    }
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
    core::Log::Info("game", "{} after {} VBlanks", reason, m_vblank.load());
    {
        constexpr double kBytesPerMib = 1024.0 * 1024.0;
        const psx::VideoStats vs = psx::GetVideoStats();
        core::Log::Debug(
            "video",
            "observe video: gpu_mem={:.2f} MiB tex_scale={}x hits={} misses={} evictions={} "
            "cache={:.2f} MiB upload_us={:.1f} vblanks={}",
            static_cast<double>(vs.vram_used_bytes) / kBytesPerMib, psx::GetTextureScale(),
            vs.tex_scale_cache_hits, vs.tex_scale_cache_misses, vs.tex_scale_evictions,
            static_cast<double>(vs.tex_scale_cache_bytes) / kBytesPerMib, vs.tex_scale_upload_us,
            m_vblank.load());
    }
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

std::optional<std::int64_t> ObservedEventVBlank(std::string_view event)
{
    const SessionObserver* observer = SessionObserver::Active();
    return observer != nullptr ? observer->EventVBlank(event) : std::nullopt;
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
