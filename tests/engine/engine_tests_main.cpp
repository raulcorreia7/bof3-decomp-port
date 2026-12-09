#include "test_dispatch.h"

#include <array>
#include <cstddef>
#include <span>

namespace engine::test
{
int RunFrameClockTest();
int RunFlightRecorderTest();
int RunMetricsTest();
int RunDiskWorkerTest();
int RunSaveCliTest();
#ifdef BOF3_TEST_HAS_SDL
int RunDigestLogTest();
int RunOverlayNavTest();
int RunEngineTest();
int RunInputHotplugTest();
#endif
} // namespace engine::test

int main(int argc, char** argv)
{
    constexpr std::array kSuites = {
        bof3::test::SuiteEntry{"frame_clock_test", &engine::test::RunFrameClockTest},
        bof3::test::SuiteEntry{"flight_recorder_test", &engine::test::RunFlightRecorderTest},
        bof3::test::SuiteEntry{"metrics_test", &engine::test::RunMetricsTest},
        bof3::test::SuiteEntry{"disk_worker_test", &engine::test::RunDiskWorkerTest},
        bof3::test::SuiteEntry{"save_cli_test", &engine::test::RunSaveCliTest},
#ifdef BOF3_TEST_HAS_SDL
        bof3::test::SuiteEntry{"digest_log_test", &engine::test::RunDigestLogTest},
        bof3::test::SuiteEntry{"overlay_nav_test", &engine::test::RunOverlayNavTest},
        bof3::test::SuiteEntry{"engine_test", &engine::test::RunEngineTest},
        bof3::test::SuiteEntry{"input_hotplug_test", &engine::test::RunInputHotplugTest},
#endif
    };
    return bof3::test::DispatchSuites(
        std::span<const char* const>(argv, static_cast<std::size_t>(argc)), kSuites);
}
