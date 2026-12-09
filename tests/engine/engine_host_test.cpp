namespace engine::test
{
int RunDiskWorkerTest();
int RunSaveCliTest();
int RunFlightRecorderTest();
} // namespace engine::test

int main()
{
    int rc = 0;
    rc |= engine::test::RunDiskWorkerTest();
    rc |= engine::test::RunSaveCliTest();
    rc |= engine::test::RunFlightRecorderTest();
    return rc == 0 ? 0 : 1;
}
