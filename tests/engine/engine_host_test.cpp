#include "engine/feature_config.h"

namespace engine::test
{
int RunDiskWorkerTest();
int RunSaveCliTest();
#if BOF3_FEATURE_CRASH_RECORDER
int RunFlightRecorderTest();
#endif
}

int main()
{
    int rc = 0;
    rc |= engine::test::RunDiskWorkerTest();
    rc |= engine::test::RunSaveCliTest();
#if BOF3_FEATURE_CRASH_RECORDER
    rc |= engine::test::RunFlightRecorderTest();
#endif
    return rc == 0 ? 0 : 1;
}
