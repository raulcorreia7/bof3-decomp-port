#pragma once

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <mutex>
#include <stop_token>
#include <thread>
#include <vector>

namespace engine
{

class DiskWorker
{
public:
    static constexpr std::size_t kMaxQueuedJobs = 32U;

    DiskWorker() = default;
    ~DiskWorker();

    DiskWorker(const DiskWorker&) = delete;
    DiskWorker& operator=(const DiskWorker&) = delete;

    void Start();
    void Shutdown();
    void Flush();

    bool EnqueueAtomicWrite(std::filesystem::path path, std::vector<std::uint8_t> bytes);
    bool EnqueueTask(std::function<void()> task);

    void WatchFile(std::filesystem::path path);
    void SyncWatchedFile();
    [[nodiscard]] bool ConsumeWatchedFileChanged() noexcept;

    [[nodiscard]] bool IsRunning() const noexcept;

private:
    struct Job
    {
        std::filesystem::path atomic_path{};
        std::vector<std::uint8_t> atomic_bytes{};
        std::function<void()> task{};
    };

    void WorkerLoop(const std::stop_token& stop_token);
    bool WaitForJobLocked(std::unique_lock<std::mutex>& lock, const std::stop_token& stop_token);
    void PollWatchedFileLocked();
    static void ExecuteJob(const Job& job);

    mutable std::mutex m_mutex;
    std::condition_variable_any m_cv;
    std::condition_variable m_idle_cv;
    std::deque<Job> m_queue;
    bool m_in_flight = false;
    bool m_running = false;

    std::filesystem::path m_watch_path;
    std::filesystem::file_time_type m_watch_mtime{};
    bool m_watch_has_mtime = false;
    std::atomic<bool> m_watch_changed{false};

    std::jthread m_thread;
};

[[nodiscard]] DiskWorker& SharedDiskWorker();

} // namespace engine
