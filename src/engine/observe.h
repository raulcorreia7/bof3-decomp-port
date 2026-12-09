#pragma once

#include "engine/metrics.h"
#include "engine/options.h"
#include "machine/images.h"
#include "machine/overlay_registry.h"
#include "platform/platform.h"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace engine
{
class AudioRecorder;
class DigestLogger;

inline constexpr int kObserveReached = 0;
inline constexpr int kObserveTimeout = 2;

class SessionObserver
{
public:
    SessionObserver() = default;
    ~SessionObserver();

    SessionObserver(const SessionObserver&) = delete;
    SessionObserver& operator=(const SessionObserver&) = delete;

    void Start(const Options& options, std::span<const ProgramImage> images,
               AudioRecorder* audio_out = nullptr, DigestLogger* digest_log = nullptr);
    void OnVBlank(std::int64_t vblank, bool display_on);
    void OnTick(const FrameSample& sample, bool presented);
    [[nodiscard]] std::optional<std::int64_t> EventVBlank(std::string_view event) const;
    void OnImagesChanged(const OverlayRegistry& registry);
    void SetHangStack(std::span<const std::uintptr_t> stack);
    [[noreturn]] void Finish(int status, const char* reason);
    void WriteReport(int status, const char* reason);

    static SessionObserver* Active() noexcept;

private:
    struct LoadedImage
    {
        std::int64_t vblank = 0;
        const char* image = nullptr;
    };

    struct Shot
    {
        std::string at;
        std::int64_t vblank = 0;
        std::string path;
    };

    void WriteShot(const VBlankAnchor& anchor, std::int64_t vblank);
    [[nodiscard]] std::vector<std::string> LogTail() const;
    void WriteReportJson(int status, const char* reason) const;

    const Options* m_options = nullptr;
    std::span<const ProgramImage> m_images;
    const OverlayRegistry* m_registry = nullptr;
    AudioRecorder* m_audio_out = nullptr;
    DigestLogger* m_digest_log = nullptr;
    std::vector<bool> m_installed;
    std::vector<LoadedImage> m_loaded;
    std::atomic<std::int64_t> m_vblank{0};
    std::int64_t m_display_off_run = 0;
    std::vector<std::int64_t> m_display_edges;
    std::vector<bool> m_shot_taken;
    double m_wall_since_present_ms = 0;
    std::vector<double> m_wall_ms_per_frame;
    std::vector<double> m_sim_ms_per_vblank;
    std::map<unsigned, std::int64_t> m_vblanks_per_tick;
    std::vector<Shot> m_shots;
    std::filesystem::path m_log;
    std::string m_vram;
    std::vector<std::uintptr_t> m_hang_stack;
    std::atomic<bool> m_finishing{false};
};

void ObserveImagesChanged(const OverlayRegistry& registry);
[[nodiscard]] std::optional<std::int64_t> ObservedEventVBlank(std::string_view event);
[[noreturn]] void ObserveFinish(int status, const char* reason);

} // namespace engine
