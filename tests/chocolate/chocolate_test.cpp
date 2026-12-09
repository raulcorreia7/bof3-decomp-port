#include "psx/disc.h"

#include "chocolate/config.h"

#include <cstdio>
#include <filesystem>
#include <vector>

#define CHECK(expr) ::chocolate::test::Check((expr), #expr, __FILE__, __LINE__)

namespace chocolate::test
{
namespace
{

int g_failures = 0;

void Check(bool ok, const char* expr, const char* file, int line)
{
    if (!ok)
    {
        std::fprintf(stderr, "%s:%d: FAILED: %s\n", file, line, expr);
        ++g_failures;
    }
}

void TestPlainConfig()
{
    Config cfg{};
    ParsePlainConfig("# comment\n"
                     "disc = \"/games/bof3.cue\" # inline\n"
                     "fullscreen = true\n"
                     "integer_scale = yes\n"
                     "volume = 0.75\n"
                     "muted = false\n"
                     "save_dir = /tmp/cards\n"
                     "unknown_key = ignored\n",
                     cfg);
    CHECK(cfg.disc == std::filesystem::path("/games/bof3.cue"));
    CHECK(cfg.fullscreen);
    CHECK(cfg.integer_scale);
    CHECK(cfg.volume > 0.74F && cfg.volume < 0.76F);
    CHECK(!cfg.muted);
    CHECK(cfg.save_dir == std::filesystem::path("/tmp/cards"));
}

void TestTomlDiscReader()
{
    const auto path = ReadDiscPathFromToml("[video]\n"
                                           "path = \"not-a-disc\"\n"
                                           "[disc]\n"
                                           "path = \"/roms/Breath of Fire III (USA).cue\"\n"
                                           "[audio]\n"
                                           "volume = 1.0\n");
    CHECK(path.has_value());
    CHECK(path == std::filesystem::path("/roms/Breath of Fire III (USA).cue"));
    CHECK(!ReadDiscPathFromToml("[video]\nfullscreen = true\n").has_value());
}

void TestCliAndAnchors()
{
    char arg0[] = "bof3-chocolate";
    char arg1[] = "--disc";
    char arg2[] = "/tmp/disc.cue";
    char arg3[] = "--vanilla";
    char arg4[] = "--headless";
    char arg5[] = "--frames";
    char arg6[] = "6000";
    char arg7[] = "--dump-vram";
    char arg8[] = "display:2+0,display:2+400";
    char arg9[] = "/tmp/vram-{}.ppm";
    char* argv[] = {arg0, arg1, arg2, arg3, arg4, arg5, arg6, arg7, arg8, arg9};
    const Options opt = ParseOptions(10, argv);
    CHECK(opt.disc == std::filesystem::path("/tmp/disc.cue"));
    CHECK(opt.headless);
    CHECK(opt.frames == 6000);
    CHECK(opt.dump_at.size() == 2U);
    CHECK(opt.dump_at[0].event == "display:2");
    CHECK(opt.dump_at[0].offset == 0);
    CHECK(opt.dump_at[1].event == "display:2");
    CHECK(opt.dump_at[1].offset == 400);
    CHECK(opt.dump_path == "/tmp/vram-{}.ppm");
}

void TestSystemCnfSerial()
{
    CHECK(psx::SerialInSystemCnf("BOOT = cdrom:\\SLUS_004.22;1\r\nTCB = 4\r\n") == "SLUS-00422");
    CHECK(psx::SerialInSystemCnf("BOOT = cdrom:\\SCES_012.34;1") == "SCES-01234");
    CHECK(!psx::SerialInSystemCnf("BOOT = cdrom:\\GAME.EXE;1").has_value());
}

} // namespace
} // namespace chocolate::test

int main()
{
    chocolate::test::TestPlainConfig();
    chocolate::test::TestTomlDiscReader();
    chocolate::test::TestCliAndAnchors();
    chocolate::test::TestSystemCnfSerial();
    if (chocolate::test::g_failures != 0)
    {
        return 1;
    }
    std::printf("chocolate tests: all passed\n");
    return 0;
}
