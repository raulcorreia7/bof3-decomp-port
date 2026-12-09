#pragma once

#include "engine/images.h"
#include "engine/options.h"
#include "engine/overlay_registry.h"
#include "platform/platform.h"

#include <atomic>
#include <cstdint>
#include <ctime>
#include <filesystem>
#include <span>
#include <string>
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
    void OnFrame();
    void OnImagesChanged(const OverlayRegistry& registry);
    void SetHangStack(std::span<const std::uintptr_t> stack);
    [[noreturn]] void Finish(int status, const char* reason);
    void WriteReport(int status, const char* reason);

    static SessionObserver* Active() noexcept;

private:
    struct LoadedImage
    {
        std::int64_t frame = 0;
        const char* image = nullptr;
    };

    void WriteShot(std::int64_t frame);
    [[nodiscard]] std::vector<std::string> LogTail() const;
    void WriteReportJson(int status, const char* reason) const;

    const Options* m_options = nullptr;
    std::span<const ProgramImage> m_images;
    const OverlayRegistry* m_registry = nullptr;
    AudioRecorder* m_audio_out = nullptr;
    DigestLogger* m_digest_log = nullptr;
    std::vector<bool> m_installed;
    std::vector<LoadedImage> m_loaded;
    std::atomic<std::int64_t> m_frame{0};
    std::clock_t m_last_clock = 0;
    std::vector<double> m_frame_cpu_ms;
    std::vector<std::string> m_shots;
    std::filesystem::path m_log;
    std::string m_vram;
    std::vector<std::uintptr_t> m_hang_stack;
    std::atomic<bool> m_finishing{false};
};

void ObserveImagesChanged(const OverlayRegistry& registry);
[[noreturn]] void ObserveFinish(int status, const char* reason);

} // namespace engine
