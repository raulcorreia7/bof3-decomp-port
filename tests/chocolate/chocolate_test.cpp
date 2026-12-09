#include "psx/cd.h"
#include "psx/disc.h"
#include "psx/memcard.h"
#include "psx/pad_bits.h"
#include "psx/psyq/libetc.h"
#include "psx/spu.h"
#include "psx/vsync.h"

#include "chocolate/config.h"
#include "core/clock.h"
#include "core/endian.h"
#include "core/hash.h"
#include "frontend/audio_out.h"
#include "frontend/pad_input.h"
#include "frontend/video_sdl3.h"

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <span>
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

void TestPlainConfigAndStrictCli()
{
    Config cfg{};
    ParsePlainConfig("# comment\n"
                     "disc = \"/games/bof3.cue\" # inline\n"
                     "card1 = '/saves/slot1.mcr'\n"
                     "card2 = /saves/slot2.mcr\n"
                     "fullscreen = true\n"
                     "integer_scale = yes\n"
                     "unknown_key = ignored\n",
                     cfg);
    CHECK(cfg.disc == std::filesystem::path("/games/bof3.cue"));
    CHECK(cfg.card1 == std::filesystem::path("/saves/slot1.mcr"));
    CHECK(cfg.card2 == std::filesystem::path("/saves/slot2.mcr"));
    CHECK(cfg.fullscreen);

    char arg0[] = "bof3-chocolate";
    char arg1[] = "/tmp/disc.cue";
    char arg2[] = "--fullscreen";
    char* argv_ok[] = {arg0, arg1, arg2};
    const Options ok = ParseOptions(3, argv_ok);
    CHECK(!ok.invalid && !ok.help && !ok.version && ok.fullscreen);
    CHECK(ok.disc == std::filesystem::path("/tmp/disc.cue"));

    char arg_ver[] = "--version";
    char* argv_ver[] = {arg0, arg_ver};
    CHECK(ParseOptions(2, argv_ver).version);
    CHECK(!VersionText().empty());

    char arg_help[] = "--help";
    char* argv_help[] = {arg0, arg_help};
    CHECK(ParseOptions(2, argv_help).help);

    for (const char* bad_flag :
         {"--integer-scale", "--headless", "--frames", "--shot", "--config", "--vanilla", "--disc"})
    {
        std::string copy(bad_flag);
        char* argv_bad[] = {arg0, copy.data()};
        CHECK(ParseOptions(2, argv_bad).invalid);
    }
}

void TestFaithfulHardwareDefaults()
{
    ApplyFaithfulDefaults(false, "Breath of Fire III (Chocolate)");
    const frontend::VideoConfigSnapshot v = frontend::GetVideoConfigSnapshot();
    CHECK(v.internal_res == 1U);
    CHECK(v.aspect_mode == frontend::AspectMode::ConsolePar);
    CHECK(v.output_filter == static_cast<int>(frontend::OutputFilter::Nearest));
    CHECK(v.post_filter == static_cast<int>(frontend::PostFilter::None));
    CHECK(v.tex_3d_filter == static_cast<int>(frontend::TextureFilter::Nearest));
    CHECK(frontend::GetTextureScale() == 0);
    CHECK(v.dither_mode == 0);
    CHECK(!v.color_24bit);
    CHECK(!v.present_linear);
    CHECK(!v.flash_reduction);
    CHECK(v.vsync_mode == frontend::kVsyncOff);
    CHECK(!psx::IsFastCdLoadEnabled());

    // PS1 NTSC 320x240 visible area aspect: (2560/2800) * (4/3) = 128/105 (PAR 32/35).
    const float ntsc_aspect = frontend::ConsoleDisplayAspect(256, 240, false);
    CHECK(std::fabs(ntsc_aspect - (128.0F / 105.0F)) < 1e-4F);

    // PS1 progressive NTSC cadence: 59.826 Hz (29913/500).
    const core::TickRate ntsc = core::TickRateFor(core::VideoStandard::Ntsc);
    CHECK(ntsc.num == 29913 && ntsc.den == 500);

    // Audio defaults: 44.1 kHz SPU, no host low-pass filter, unmuted.
    CHECK(psx::kSpuSampleRate == 44100U);
    frontend::AudioOut audio;
    CHECK(!audio.IsLowPassEnabled());
    CHECK(!audio.IsOutputMuted());

    // Memory card hardware latency and 128 KB standard image.
    CHECK(psx::kMemCardSize == std::size_t{128U} * 1024U);
    CHECK(psx::kMemCardReadFrameVBlanks == 1 && psx::kMemCardWriteFrameVBlanks == 2);
    CHECK(psx::kMemCardLoadFrames == 16 && psx::kMemCardFormatFrames == 37);

    // Digital pad only: touch pad maps fixed regions cleanly.
    CHECK(frontend::TouchPointToPadBit(0.05F, 0.72F) == psx::PadBit::kLeft);
    CHECK(frontend::TouchPointToPadBit(0.95F, 0.72F) == psx::PadBit::kCircle);
    CHECK(frontend::TouchPointToPadBit(0.85F, 0.85F) == psx::PadBit::kCross);
    CHECK(frontend::TouchPointToPadBit(0.05F, 0.10F) == psx::PadBit::kL2);
    CHECK(frontend::TouchPointToPadBit(0.55F, 0.90F) == psx::PadBit::kStart);
    CHECK(frontend::TouchPointToPadBit(0.50F, 0.50F) == 0U);
}

void TestDeterministicHBlankGpuModel()
{
    psx::ResetVSyncState();
    const int idle_line = VSync(1);
    CHECK(idle_line > 0 && idle_line < 0xF1);

    // Light frame stays below BoF3's encounter-suppression threshold (0xF1 = 241).
    psx::ConsumeOneVBlank();
    psx::NoteGpuCycles(200'000U);
    const int normal_line = VSync(1);
    CHECK(normal_line > idle_line && normal_line < 0xF1);

    // Heavy GPU frame deterministically reaches >= 0xF1 and clamps to NTSC 262.
    psx::ConsumeOneVBlank();
    psx::NoteGpuCycles(800'000U);
    const int heavy_line = VSync(1);
    CHECK(heavy_line >= 0xF1 && heavy_line <= 262);

    // Snapshot preserves accumulated GPU cycles deterministically.
    psx::ConsumeOneVBlank();
    psx::NoteGpuCycles(750'000U);
    std::vector<std::uint8_t> snap;
    CHECK(psx::CaptureVSyncSnapshot(snap));
    psx::ConsumeOneVBlank();
    CHECK(psx::RestoreVSyncSnapshot(snap));
    CHECK(VSync(1) >= 0xF1);
}

void TestSpuHardwareAccuracy()
{
    auto spu_ptr = std::make_unique<psx::Spu>();
    psx::Spu& spu = *spu_ptr;
    spu.Init();

    // 1. Noise LFSR runs continuously at 44.1 kHz even with no noise voices active.
    spu.WriteReg(0x1AAU, 0xC000U | (15U << 10U)); // SPU enable, unmute, max noise shift
    std::array<std::int16_t, 64> pcm{};
    spu.PullSamples(pcm.data(), 32, nullptr);
    std::vector<std::uint8_t> s1(psx::Spu::SnapshotSize());
    CHECK(spu.CaptureSnapshot(s1.data(), s1.size()));
    spu.PullSamples(pcm.data(), 32, nullptr);
    std::vector<std::uint8_t> s2(psx::Spu::SnapshotSize());
    CHECK(spu.CaptureSnapshot(s2.data(), s2.size()));
    CHECK(s1 != s2);

    // 2. Volume sweep: negative phase increase uses (-8 + bits) and reads back at 0x200..0x25E.
    spu.Reset(false);
    spu.Init();
    // Voice 0 left: sweep mode (bit 15), linear (0), increase (0), negative phase (bit 12), shift
    // 0, step 0 -> step = -8 * 2048 = -16384 per tick.
    spu.WriteReg(0x000U, 0x9000U);
    spu.WriteReg(0x002U, 0x3FFFU);
    spu.WriteReg(0x004U, 0x1000U);
    spu.WriteReg(0x006U, 0x0200U); // start addr 0x1000
    spu.WriteReg(0x008U, 0x00FFU); // fast attack
    spu.WriteReg(0x00AU, 0x0000U);
    spu.WriteReg(0x188U, 0x0001U); // key on voice 0
    spu.PullSamples(pcm.data(), 1, nullptr);
    const auto cur_vl = static_cast<std::int16_t>(spu.ReadReg(0x200U));
    CHECK(cur_vl == -16384);

    // 3. SPUSTAT bit 11 tracks capture half directly from m_capture_pos.
    spu.Reset(false);
    spu.Init();
    CHECK((spu.ReadReg(0x1AEU) & (1U << 11U)) == 0U);
    std::array<std::int16_t, 512> cap_pcm{};
    spu.PullSamples(cap_pcm.data(), 256, nullptr);
    CHECK((spu.ReadReg(0x1AEU) & (1U << 11U)) != 0U);
    spu.PullSamples(cap_pcm.data(), 256, nullptr);
    CHECK((spu.ReadReg(0x1AEU) & (1U << 11U)) == 0U);
}

void TestMemCardExplicitPathAndSerial()
{
    psx::CDiskCardStore store("/tmp/bof3-default-saves");
    store.SetCardPath(0, "/custom/cardA.mcr");
    store.SetCardPath(1, "rel_cardB.mcr");
    CHECK(store.CardPath(0) == std::filesystem::path("/custom/cardA.mcr"));
    CHECK(store.CardPath(1) == std::filesystem::path("/tmp/bof3-default-saves/rel_cardB.mcr"));

    CHECK(psx::SerialInSystemCnf("BOOT = cdrom:\\SLUS_004.22;1\r\nTCB = 4\r\n") == "SLUS-00422");
    CHECK(psx::SerialInSystemCnf("BOOT = cdrom:\\SCES_012.34;1") == "SCES-01234");
    CHECK(!psx::SerialInSystemCnf("BOOT = cdrom:\\GAME.EXE;1").has_value());

    // Endian-independent 16-bit helpers match canonical little-endian byte order.
    const std::array<std::uint8_t, 4> le_bytes = {0x34U, 0x12U, 0xFEU, 0xCAU};
    std::array<std::uint16_t, 2> words{};
    core::CopyLe16ToNative(le_bytes, words);
    CHECK(words[0] == 0x1234U && words[1] == 0xCAFEU);
    CHECK(core::Fnv1a64Le16(std::span<const std::uint16_t>(words)) == core::Fnv1a64(le_bytes));
    const std::array<std::int16_t, 2> s16_words = {static_cast<std::int16_t>(0x1234),
                                                   static_cast<std::int16_t>(0xCAFE)};
    CHECK(core::Fnv1a64Le16(std::span<const std::int16_t>(s16_words)) == core::Fnv1a64(le_bytes));
}

} // namespace
} // namespace chocolate::test

int main()
{
    chocolate::test::TestPlainConfigAndStrictCli();
    chocolate::test::TestFaithfulHardwareDefaults();
    chocolate::test::TestDeterministicHBlankGpuModel();
    chocolate::test::TestSpuHardwareAccuracy();
    chocolate::test::TestMemCardExplicitPathAndSerial();
    if (chocolate::test::g_failures != 0)
    {
        return 1;
    }
    std::printf("chocolate tests: all passed\n");
    return 0;
}
