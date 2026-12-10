namespace psx::test
{
int RunConsoleTest();
int RunArenaTest();
int RunSnapshotTest();
int RunAudioTest();
int RunDiscTest();
int RunPsyqLibcTest();
#ifdef BOF3_TEST_HAS_SDL
int RunAudioCdVsyncTest();
int RunMemcardTest();
#endif
} // namespace psx::test

int main()
{
    int rc = 0;
    rc |= psx::test::RunConsoleTest();
    rc |= psx::test::RunArenaTest();
    rc |= psx::test::RunSnapshotTest();
    rc |= psx::test::RunAudioTest();
    rc |= psx::test::RunDiscTest();
    rc |= psx::test::RunPsyqLibcTest();
#ifdef BOF3_TEST_HAS_SDL
    rc |= psx::test::RunAudioCdVsyncTest();
    rc |= psx::test::RunMemcardTest();
#endif
    return rc == 0 ? 0 : 1;
}
