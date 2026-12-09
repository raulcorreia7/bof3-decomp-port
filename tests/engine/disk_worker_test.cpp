#include "core/fs.h"
#include "engine/worker.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

#define CHECK(expr) ::engine::test::Check((expr), #expr, __FILE__, __LINE__)

namespace engine::test
{
namespace
{
int g_failures = 0;

void Check(bool ok, const char* what, const char* file, int line)
{
    if (!ok)
    {
        std::fprintf(stderr, "%s:%d: FAILED: %s\n", file, line, what);
        ++g_failures;
    }
}

namespace fs = std::filesystem;

fs::path MakeTempDir()
{
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const fs::path dir = fs::temp_directory_path() / ("bof3-disk-worker-" + std::to_string(stamp));
    fs::remove_all(dir);
    fs::create_directories(dir);
    return dir;
}

void TestAtomicWriteAndFlush(const fs::path& dir)
{
    CDiskWorker worker;
    worker.Start();
    CHECK(worker.IsRunning());

    const fs::path target = dir / "card1.mcr";
    const std::vector<std::uint8_t> first = {1U, 2U, 3U, 4U};
    const std::vector<std::uint8_t> latest = {9U, 8U, 7U, 6U, 5U};
    CHECK(worker.EnqueueAtomicWrite(target, first));
    CHECK(worker.EnqueueAtomicWrite(target, latest));
    worker.Flush();

    const auto read_back = core::ReadFileBytes(target);
    CHECK(read_back.has_value() && *read_back == latest);

    std::atomic<bool> ran_off_main{false};
    const std::thread::id main_id = std::this_thread::get_id();
    CHECK(worker.EnqueueTask([&]() { ran_off_main.store(std::this_thread::get_id() != main_id); }));
    worker.Shutdown();
    CHECK(!worker.IsRunning());
    CHECK(ran_off_main.load());
}

void TestWatchedFileChange(const fs::path& dir)
{
    const fs::path cfg = dir / "bof3.toml";
    CHECK(core::WriteFileAtomic(cfg, std::vector<std::uint8_t>{'a', '\n'}));

    CDiskWorker worker;
    worker.Start();
    worker.WatchFile(cfg);
    CHECK(!worker.ConsumeWatchedFileChanged());

    // Advance mtime explicitly so coarse filesystem timestamps always register a change.
    std::error_code ec;
    const auto old_time = fs::last_write_time(cfg, ec);
    CHECK(!ec);
    fs::last_write_time(cfg, old_time + std::chrono::seconds(2), ec);
    CHECK(!ec);

    bool detected = false;
    for (int i = 0; i < 30 && !detected; ++i)
    {
        if (worker.ConsumeWatchedFileChanged())
        {
            detected = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    CHECK(detected);
    CHECK(!worker.ConsumeWatchedFileChanged());
    worker.Shutdown();
}

void RunDiskWorkerTests()
{
    const fs::path dir = MakeTempDir();
    TestAtomicWriteAndFlush(dir);
    TestWatchedFileChange(dir);
    std::error_code ec;
    fs::remove_all(dir, ec);
}
} // namespace

int RunDiskWorkerTest()
{
    RunDiskWorkerTests();
    if (g_failures != 0)
    {
        return 1;
    }
    std::printf("disk_worker tests: all passed\n");
    return 0;
}

} // namespace engine::test

int main()
{
    return engine::test::RunDiskWorkerTest();
}
