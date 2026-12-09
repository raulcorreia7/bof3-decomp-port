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

class IFileWorker
{
public:
    virtual ~IFileWorker() = default;

    virtual bool EnqueueAtomicWrite(std::filesystem::path path,
                                    std::vector<std::uint8_t> bytes) = 0;
    virtual bool EnqueueTask(std::function<void()> task) = 0;
    virtual void WatchFile(std::filesystem::path path) = 0;
    virtual void SyncWatchedFile() = 0;
    [[nodiscard]] virtual bool ConsumeWatchedFileChanged() noexcept = 0;
};

class CDiskWorker final : public IFileWorker
{
public:
    static constexpr std::size_t kMaxQueuedJobs = 32U;

    CDiskWorker() = default;
    ~CDiskWorker() override;

    CDiskWorker(const CDiskWorker&) = delete;
    CDiskWorker& operator=(const CDiskWorker&) = delete;

    void Start();
    void Shutdown();
    void Flush();

    bool EnqueueAtomicWrite(std::filesystem::path path, std::vector<std::uint8_t> bytes) override;
    bool EnqueueTask(std::function<void()> task) override;

    void WatchFile(std::filesystem::path path) override;
    void SyncWatchedFile() override;
    [[nodiscard]] bool ConsumeWatchedFileChanged() noexcept override;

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

[[nodiscard]] CDiskWorker& SharedDiskWorker();

} // namespace engine
