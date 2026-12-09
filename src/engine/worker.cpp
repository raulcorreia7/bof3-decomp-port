#include "engine/worker.h"

#include "core/fs.h"
#include "core/log.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace engine
{
namespace
{
constexpr auto kWatchPollInterval = std::chrono::milliseconds(500);
}

CDiskWorker::~CDiskWorker()
{
    Shutdown();
}

void CDiskWorker::Start()
{
    std::scoped_lock lock(m_mutex);
    if (m_running)
    {
        return;
    }
    m_running = true;
    m_stop_requested.store(false, std::memory_order_release);
    m_thread = std::thread([this]() { WorkerLoop(); });
}

void CDiskWorker::Shutdown()
{
    Flush();
    {
        std::scoped_lock lock(m_mutex);
        if (!m_running)
        {
            return;
        }
        m_running = false;
        m_stop_requested.store(true, std::memory_order_release);
    }
    m_cv.notify_all();
    if (m_thread.joinable())
    {
        m_thread.join();
    }
}

void CDiskWorker::Flush()
{
    std::unique_lock lock(m_mutex);
    m_idle_cv.wait(lock, [this]() { return m_queue.empty() && !m_in_flight; });
}

bool CDiskWorker::EnqueueAtomicWrite(std::filesystem::path path, std::vector<std::uint8_t> bytes)
{
    if (path.empty())
    {
        return false;
    }
    {
        std::scoped_lock lock(m_mutex);
        if (!m_running)
        {
            std::string error;
            if (!core::WriteFileAtomic(path, bytes, &error))
            {
                core::Log::Warn("disk", "{}", error);
                return false;
            }
            return true;
        }
        for (Job& queued : m_queue)
        {
            if (!queued.atomic_path.empty() && queued.atomic_path == path)
            {
                queued.atomic_bytes = std::move(bytes);
                return true;
            }
        }
        if (m_queue.size() >= kMaxQueuedJobs)
        {
            core::Log::Warn("disk", "disk worker queue full; dropping write for \"{}\"",
                            path.string());
            return false;
        }
        m_queue.push_back(Job{.atomic_path = std::move(path), .atomic_bytes = std::move(bytes)});
    }
    m_cv.notify_one();
    return true;
}

bool CDiskWorker::EnqueueTask(std::function<void()> task)
{
    if (!task)
    {
        return false;
    }
    {
        std::scoped_lock lock(m_mutex);
        if (!m_running)
        {
            task();
            return true;
        }
        if (m_queue.size() >= kMaxQueuedJobs)
        {
            core::Log::Warn("disk", "disk worker queue full; dropping async task");
            return false;
        }
        m_queue.push_back(Job{.task = std::move(task)});
    }
    m_cv.notify_one();
    return true;
}

void CDiskWorker::WatchFile(std::filesystem::path path)
{
    std::scoped_lock lock(m_mutex);
    m_watch_path = std::move(path);
    m_watch_changed.store(false, std::memory_order_release);
    if (m_watch_path.empty())
    {
        m_watch_has_mtime = false;
        return;
    }
    std::error_code ec;
    m_watch_mtime = std::filesystem::last_write_time(m_watch_path, ec);
    m_watch_has_mtime = !ec;
    m_cv.notify_one();
}

void CDiskWorker::SyncWatchedFile()
{
    std::scoped_lock lock(m_mutex);
    if (m_watch_path.empty())
    {
        return;
    }
    std::error_code ec;
    const auto mtime = std::filesystem::last_write_time(m_watch_path, ec);
    if (!ec)
    {
        m_watch_mtime = mtime;
        m_watch_has_mtime = true;
    }
    m_watch_changed.store(false, std::memory_order_release);
}

bool CDiskWorker::ConsumeWatchedFileChanged() noexcept
{
    return m_watch_changed.exchange(false, std::memory_order_acq_rel);
}

bool CDiskWorker::IsRunning() const noexcept
{
    std::scoped_lock lock(m_mutex);
    return m_running;
}

void CDiskWorker::PollWatchedFileLocked()
{
    if (m_watch_path.empty())
    {
        return;
    }
    std::error_code ec;
    const auto mtime = std::filesystem::last_write_time(m_watch_path, ec);
    if (ec)
    {
        return;
    }
    if (!m_watch_has_mtime || mtime != m_watch_mtime)
    {
        m_watch_mtime = mtime;
        m_watch_has_mtime = true;
        m_watch_changed.store(true, std::memory_order_release);
    }
}

void CDiskWorker::ExecuteJob(const Job& job)
{
    if (!job.atomic_path.empty())
    {
        std::string error;
        if (!core::WriteFileAtomic(job.atomic_path, job.atomic_bytes, &error))
        {
            core::Log::Warn("disk", "{}", error);
        }
    }
    if (job.task)
    {
        job.task();
    }
}

bool CDiskWorker::WaitForJobLocked(std::unique_lock<std::mutex>& lock)
{
    while (m_queue.empty())
    {
        if (m_stop_requested.load(std::memory_order_acquire))
        {
            return false;
        }
        if (m_watch_path.empty())
        {
            m_cv.wait(
                lock, [this]()
                { return !m_queue.empty() || m_stop_requested.load(std::memory_order_acquire); });
            continue;
        }
        (void)m_cv.wait_for(
            lock, kWatchPollInterval, [this]()
            { return !m_queue.empty() || m_stop_requested.load(std::memory_order_acquire); });
        if (!m_stop_requested.load(std::memory_order_acquire))
        {
            PollWatchedFileLocked();
        }
    }
    return true;
}

void CDiskWorker::WorkerLoop()
{
    std::unique_lock lock(m_mutex);
    while (WaitForJobLocked(lock))
    {
        Job job = std::move(m_queue.front());
        m_queue.pop_front();
        m_in_flight = true;
        lock.unlock();
        ExecuteJob(job);
        lock.lock();
        m_in_flight = false;
        if (m_queue.empty())
        {
            m_idle_cv.notify_all();
        }
    }
}

CDiskWorker& SharedDiskWorker()
{
    static CDiskWorker s_worker;
    return s_worker;
}

} // namespace engine
