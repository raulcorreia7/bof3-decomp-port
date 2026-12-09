#include "test_dispatch.h"

#include <array>
#include <cstddef>
#include <span>

namespace psx::test
{
int RunConsoleTest();
int RunArenaTest();
int RunSnapshotTest();
int RunAudioTest();
int RunDiscTest();
int RunAudioCdVsyncTest();
} // namespace psx::test

int main(int argc, char** argv)
{
    constexpr std::array<bof3::test::SuiteEntry, 6> kSuites = {{
        {"console_test", &psx::test::RunConsoleTest},
        {"arena_test", &psx::test::RunArenaTest},
        {"snapshot_test", &psx::test::RunSnapshotTest},
        {"audio_test", &psx::test::RunAudioTest},
        {"disc_test", &psx::test::RunDiscTest},
        {"audio_cd_vsync_test", &psx::test::RunAudioCdVsyncTest},
    }};
    return bof3::test::DispatchSuites(
        std::span<const char* const>(argv, static_cast<std::size_t>(argc)), kSuites);
}
