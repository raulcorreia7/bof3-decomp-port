#pragma once

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

namespace engine
{

class DiskWorker final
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

    void WorkerLoop();
    bool WaitForJobLocked(std::unique_lock<std::mutex>& lock);
    void PollWatchedFileLocked();
    static void ExecuteJob(const Job& job);

    mutable std::mutex m_mutex;
    std::condition_variable m_cv;
    std::condition_variable m_idle_cv;
    std::deque<Job> m_queue;
    bool m_in_flight = false;
    bool m_running = false;
    std::atomic<bool> m_stop_requested{false};

    std::filesystem::path m_watch_path;
    std::filesystem::file_time_type m_watch_mtime{};
    bool m_watch_has_mtime = false;
    std::atomic<bool> m_watch_changed{false};

    std::thread m_thread;
};

[[nodiscard]] DiskWorker& SharedDiskWorker();

} // namespace engine
