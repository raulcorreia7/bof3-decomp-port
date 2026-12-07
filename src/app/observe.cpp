#include "observe.h"

#include "core/log.h"
#include "core/options.h"
#include "core/overlay_registry.h"
#if UINTPTR_MAX == 0xFFFFFFFFu
#include "dev/call_redirect.h"
#endif
#include "sdk/stubs.h"

#include "audio_out.h"
#include <SDL3/SDL_pixels.h>
#include <SDL3/SDL_surface.h>
#include <psyz/video.h>

#include <algorithm>
#include <array>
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

#if defined(__linux__)
#include <csignal>  // IWYU pragma: keep
#include <pthread.h>
#include <sys/uio.h>
#include <ucontext.h>  // IWYU pragma: keep
#include <unistd.h>
#endif

#define TOML_EXCEPTIONS 0
#include <toml++/toml.hpp>

namespace bof3::observe {

extern "C" const char __executable_start;  // NOLINT
extern "C" const char etext;  // NOLINT

namespace {
constexpr int kHangSeconds = 20;
constexpr std::size_t kLogTailLines = 20;
constexpr int kVramWidth = 1024;
constexpr int kBytesPerPixel = 3;
constexpr double kMsPerSecond = 1000.0;
constexpr double kP50 = 0.5;
constexpr double kP99 = 0.99;

struct Loaded {
    long frame;
    const char* image;
};

struct State {
    const Options* options = nullptr;
    std::span<const ProgramImage> images;
    const OverlayRegistry* registry = nullptr;
    std::vector<bool> installed;
    std::vector<Loaded> loaded;
    std::atomic<long> frame{0};
    std::clock_t last_clock = 0;
    std::vector<double> frame_cpu_ms;
    std::vector<std::string> shots;
    std::filesystem::path log;
    std::string vram;
    std::atomic<bool> finishing{false};
};

State g_state;

bool SavePng(const std::filesystem::path& path, unsigned char* rgb, int width, int x, int y, int w,
             int h) {
    unsigned char* origin = rgb + ((static_cast<std::ptrdiff_t>(y) * width + x) * kBytesPerPixel);
    SDL_Surface* surface =
        SDL_CreateSurfaceFrom(w, h, SDL_PIXELFORMAT_RGB24, origin, width * kBytesPerPixel);
    const bool ok = surface && SDL_SavePNG(surface, path.string().c_str());
    SDL_DestroySurface(surface);
    std::free(rgb);
    return ok;
}

bool WriteVramPng(const std::filesystem::path& path) {
    int width = 0;
    int height = 0;
    unsigned char* rgb = Psyz_VideoAllocVramDump(&width, &height);
    if (!rgb) {
        return false;
    }
    const int scale = std::max(1, width / kVramWidth);
    return SavePng(path, rgb, width, 0, 0, kVramWidth * scale, kVramWidth / 2 * scale);
}

void WriteShot(long frame) {
    int width = 0;
    int height = 0;
    unsigned char* rgb = Psyz_VideoAllocCapturedFrame(&width, &height);
    const auto path = g_state.options->out_dir / ("shot-" + std::to_string(frame) + ".png");
    if (rgb && SavePng(path, rgb, width, 0, 0, width, height)) {
        g_state.shots.push_back(path.string());
    }
}

std::vector<std::string> LogTail() {
    std::deque<std::string> tail;
    std::ifstream in(g_state.log);
    for (std::string line; std::getline(in, line);) {
        tail.push_back(std::move(line));
        if (tail.size() > kLogTailLines) {
            tail.pop_front();
        }
    }
    return {tail.begin(), tail.end()};
}

toml::array LoadedImages() {
    toml::array images;
    for (const Loaded& loaded : g_state.loaded) {
        images.push_back(toml::table{{"frame", loaded.frame}, {"image", loaded.image}});
    }
    return images;
}

toml::array StubsHit() {
    toml::array stubs;
    for (const StubHit& stub : StubHits()) {
        stubs.push_back(
            toml::table{{"name", stub.name}, {"calls", static_cast<std::int64_t>(stub.calls)}});
    }
    return stubs;
}

#if UINTPTR_MAX == 0xFFFFFFFFu
const char* NativeFunctionAt(std::uint32_t host_pc) {
    const char* name = "?";
    std::uint32_t best = 0;
    for (const ProgramImage& image : g_state.images) {
        for (const ImageFunction& function : image.functions) {
            const auto native =
                static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(function.native));
            if (function.HasBody() && native <= host_pc && native > best) {
                best = native;
                name = function.name;
            }
        }
    }
    return name;
}
#endif

toml::array LowReadsHit() {
    toml::array sites;
#if UINTPTR_MAX == 0xFFFFFFFFu
    for (const LowRead& site : LowReads()) {
        sites.push_back(toml::table{{"function", NativeFunctionAt(site.host_pc)},
                                    {"host_pc", std::format("0x{:08X}", site.host_pc)},
                                    {"address", std::format("0x{:08X}", site.address)},
                                    {"hits", static_cast<std::int64_t>(site.hits)}});
    }
#endif
    return sites;
}

toml::array Strings(const std::vector<std::string>& lines) {
    toml::array array;
    for (const std::string& line : lines) {
        array.push_back(line);
    }
    return array;
}

double Percentile(std::vector<double> samples, double p) {
    if (samples.empty()) {
        return 0;
    }
    const auto at = static_cast<std::size_t>(p * static_cast<double>(samples.size() - 1));
    std::ranges::nth_element(samples, samples.begin() + static_cast<std::ptrdiff_t>(at));
    return samples[at];
}

#if defined(__linux__)
constexpr std::size_t kMaxStack = 32;
constexpr std::size_t kScanWords = 2048;
std::array<std::uintptr_t, kMaxStack> g_hang_stack{};
std::atomic<int> g_hang_depth{-1};
pthread_t g_game_thread;

std::atomic<std::uintptr_t> g_hang_esp{0};

void SampleStack([[maybe_unused]] int signal, [[maybe_unused]] siginfo_t* info, void* context) {
#if defined(__x86_64__)
    const auto& regs = static_cast<ucontext_t*>(context)->uc_mcontext.gregs;
    g_hang_stack[0] = static_cast<std::uintptr_t>(regs[REG_RIP]);
    g_hang_esp = static_cast<std::uintptr_t>(regs[REG_RSP]);
    g_hang_depth = 1;
#elif defined(__i386__)
    const auto& regs = static_cast<ucontext_t*>(context)->uc_mcontext.gregs;
    g_hang_stack[0] = static_cast<std::uintptr_t>(regs[REG_EIP]);
    g_hang_esp = static_cast<std::uintptr_t>(regs[REG_ESP]);
    g_hang_depth = 1;
#else
    (void)context;
    g_hang_depth = 0;
#endif
}

void ScanHangStack() {
    std::array<std::uintptr_t, kScanWords> words{};
    iovec local{.iov_base = words.data(), .iov_len = sizeof(words)};
    iovec remote{.iov_base = reinterpret_cast<void*>(g_hang_esp.load()), .iov_len = sizeof(words)};
    const auto read = process_vm_readv(getpid(), &local, 1, &remote, 1, 0);
    const auto text_begin = reinterpret_cast<std::uintptr_t>(&__executable_start);
    const auto text_end = reinterpret_cast<std::uintptr_t>(&etext);
    std::size_t depth = 1;
    const auto count = read > 0 ? static_cast<std::size_t>(read) / sizeof(std::uintptr_t) : 0;
    for (std::size_t i = 0; i < count && depth < kMaxStack; ++i) {
        if (words[i] >= text_begin && words[i] < text_end) {
            g_hang_stack[depth++] = words[i];
        }
    }
    g_hang_depth = static_cast<int>(depth);
}

void SampleGameThread() {
    struct sigaction action{};
    action.sa_sigaction = SampleStack;
    action.sa_flags = SA_SIGINFO;
    sigaction(SIGPROF, &action, nullptr);
    pthread_kill(g_game_thread, SIGPROF);
    for (int i = 0; i < 100 && g_hang_depth.load() < 0; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    if (g_hang_depth.load() > 0) {
        ScanHangStack();
    }
}
#endif

void Watchdog() {
    long seen = -1;
    int still = 0;
    for (;;) {
        std::this_thread::sleep_for(std::chrono::seconds(1));
        const long now = g_state.frame.load();
        still = (now == seen) ? still + 1 : 0;
        seen = now;
        if (still >= kHangSeconds) {
#if defined(__linux__)
            SampleGameThread();
#endif
            Finish(kTimeout, "hang: no frame for 20 s");
        }
    }
}

}

void Start(const Options& options, std::span<const ProgramImage> images) {
    g_state.options = &options;
    g_state.images = images;
    g_state.installed.assign(images.size(), false);
#if defined(__linux__)
    g_game_thread = pthread_self();
#endif
    if (options.headless) {
        SDL_setenv_unsafe("SDL_VIDEO_DRIVER", "offscreen", 1);
        SDL_setenv_unsafe("SDL_AUDIO_DRIVER", "dummy", 1);
    }
    if (options.out_dir.empty()) {
        return;
    }

    std::error_code ec;
    std::filesystem::create_directories(options.out_dir, ec);
    g_state.log = options.out_dir / "log.txt";
    const std::ofstream truncate(g_state.log, std::ios::trunc);
    if (!std::freopen(g_state.log.string().c_str(), "a", stdout) ||
        !std::freopen(g_state.log.string().c_str(), "a", stderr)) {
        g_state.log.clear();
    }
    std::setvbuf(stdout, nullptr, _IOLBF, 0);
    std::thread(Watchdog).detach();
}

void OnFrame() {
    const long frame = ++g_state.frame;
    const std::clock_t now = std::clock();
    if (g_state.last_clock != 0) {
        g_state.frame_cpu_ms.push_back(static_cast<double>(now - g_state.last_clock) *
                                       kMsPerSecond / CLOCKS_PER_SEC);
    }
    g_state.last_clock = now;

    const Options& options = *g_state.options;
    if (std::ranges::find(options.shots, frame) != options.shots.end()) {
        WriteShot(frame);
    }
    if (options.frames > 0 && frame >= options.frames) {
        if (options.until_image.empty()) {
            Finish(kReached, "frames reached");
        }
        Finish(kTimeout, "timeout before the --until image installed");
    }
}

void OnImagesChanged(const OverlayRegistry& registry) {
    g_state.registry = &registry;
    const auto images = registry.All();
    if (g_state.installed.size() != images.size()) {
        g_state.installed.assign(images.size(), false);
    }
    for (std::size_t i = 0; i < images.size(); ++i) {
        const ProgramImage& image = images[i];
        const bool now = registry.IsInstalled(image);
        if (now && !g_state.installed[i]) {
            g_state.loaded.push_back({g_state.frame.load(), image.name});
            if (g_state.options && g_state.options->until_image == image.name) {
                g_state.installed[i] = now;
                Finish(kReached, "the --until image installed");
            }
        }
        g_state.installed[i] = now;
    }
}

void WriteReport(int status, const char* reason) {
    if (!g_state.options || g_state.options->report.empty() || g_state.finishing.exchange(true)) {
        return;
    }
    const Options& options = *g_state.options;
    if (options.vram_dump) {
        const auto path = options.out_dir / "vram.png";
        if (WriteVramPng(path)) {
            g_state.vram = path.string();
        }
    }
    std::fflush(nullptr);

    toml::array stack;
#if defined(__linux__)
    for (int i = 0; i < g_hang_depth.load(); ++i) {
        stack.push_back(std::format("0x{:08X}", g_hang_stack[static_cast<std::size_t>(i)]));
    }
#endif
    const auto missing = g_state.registry ? g_state.registry->MissingBodies().size() : 0;
#if UINTPTR_MAX == 0xFFFFFFFFu
    const auto low_read_sites = static_cast<std::int64_t>(LowReads().size());
#else
    const std::int64_t low_read_sites = 0;
#endif
    const toml::table report{
        {"schema", 1},
        {"status", status},
        {"reason", reason},
        {"frames", g_state.frame.load()},
        {"seed", static_cast<std::int64_t>(options.soak_seed)},
        {"images", LoadedImages()},
        {"counts", toml::table{{"no_native", static_cast<std::int64_t>(missing)},
                               {"low_read_sites", low_read_sites}}},
        {"low_reads", LowReadsHit()},
        {"stubs", StubsHit()},
        {"frame_cpu_ms", toml::table{{"p50", Percentile(g_state.frame_cpu_ms, kP50)},
                                     {"p99", Percentile(g_state.frame_cpu_ms, kP99)}}},
        {"stack", std::move(stack)},
        {"log_tail", Strings(LogTail())},
        {"artifacts", toml::table{{"log", g_state.log.string()},
                                  {"vram", g_state.vram},
                                  {"shots", Strings(g_state.shots)}}},
    };
    std::ofstream out(options.report);
    auto json = toml::json_formatter{report};
    out << json << "\n";
}

void Finish(int status, const char* reason) {
    Log::Info("game", "{} after {} frames", reason, g_state.frame.load());
    ReportStubs();
    WriteReport(status, reason);
    CloseAudioOut();
    std::fflush(nullptr);
    std::_Exit(status);
}

}
