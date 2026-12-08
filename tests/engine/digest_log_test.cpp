#include "core/hash.h"
#include "engine/digest_log.h"
#include "engine/options.h"

#include <array>
#include <cstdint>
#include <cstdio>
#include <span>
#include <string>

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

void TestFnv1a64Vectors()
{
    constexpr std::uint64_t kExpectedEmpty = 0xcbf29ce484222325ULL;
    constexpr std::uint64_t kExpectedFoobar = 0x85944171f73967e8ULL;

    CHECK(core::Fnv1a64({}) == kExpectedEmpty);

    constexpr std::array<std::uint8_t, 6> kFoobar = {'f', 'o', 'o', 'b', 'a', 'r'};
    CHECK(core::Fnv1a64(kFoobar) == kExpectedFoobar);

    const std::span<const std::uint8_t> full(kFoobar);
    const std::uint64_t split =
        core::Fnv1a64Update(core::Fnv1a64(full.subspan(0, 3)), full.subspan(3));
    CHECK(split == kExpectedFoobar);
}

void TestComputeAndEmptyDigests()
{
    const std::array<std::uint8_t, 16> ram{};
    const std::array<std::uint8_t, 8> scratchpad{};
    const std::array<std::uint8_t, 16> vram{};
    const std::array<std::uint8_t, 16> spu_ram{};
    const std::array<std::int16_t, 4> pcm{100, -200, 300, -400};

    const VBlankDigests base = ComputeVBlankDigests(42U, ram, scratchpad, vram, spu_ram, pcm);
    const VBlankDigests repeat = ComputeVBlankDigests(42U, ram, scratchpad, vram, spu_ram, pcm);
    CHECK(base.frame == 42U);
    CHECK(base.ram == repeat.ram && base.ram != 0ULL);
    CHECK(base.scratchpad == repeat.scratchpad && base.scratchpad != 0ULL);
    CHECK(base.vram == repeat.vram && base.vram != 0ULL);
    CHECK(base.spu_ram == repeat.spu_ram && base.spu_ram != 0ULL);
    CHECK(base.audio_pcm == repeat.audio_pcm && base.audio_pcm != core::kFnv1a64OffsetBasis);

    const VBlankDigests empty = ComputeVBlankDigests(0U, {}, {}, {}, {}, {});
    CHECK(empty.ram == 0ULL);
    CHECK(empty.scratchpad == 0ULL);
    CHECK(empty.vram == 0ULL);
    CHECK(empty.spu_ram == 0ULL);
    CHECK(empty.audio_pcm == core::kFnv1a64OffsetBasis);
}

void TestMutationSensitivity()
{
    std::array<std::uint8_t, 16> ram{};
    std::array<std::uint8_t, 8> scratchpad{};
    std::array<std::uint8_t, 16> vram{};
    std::array<std::uint8_t, 16> spu_ram{};
    std::array<std::int16_t, 4> pcm{100, -200, 300, -400};
    const VBlankDigests base = ComputeVBlankDigests(42U, ram, scratchpad, vram, spu_ram, pcm);

    ram[7] ^= 0x01U;
    const VBlankDigests ram_mut = ComputeVBlankDigests(42U, ram, scratchpad, vram, spu_ram, pcm);
    CHECK(ram_mut.ram != base.ram && ram_mut.scratchpad == base.scratchpad &&
          ram_mut.vram == base.vram && ram_mut.spu_ram == base.spu_ram &&
          ram_mut.audio_pcm == base.audio_pcm);
    ram[7] ^= 0x01U;

    scratchpad[3] ^= 0x80U;
    CHECK(ComputeVBlankDigests(42U, ram, scratchpad, vram, spu_ram, pcm).scratchpad !=
          base.scratchpad);
    scratchpad[3] ^= 0x80U;

    vram[12] ^= 0x40U;
    CHECK(ComputeVBlankDigests(42U, ram, scratchpad, vram, spu_ram, pcm).vram != base.vram);
    vram[12] ^= 0x40U;

    spu_ram[5] ^= 0x20U;
    CHECK(ComputeVBlankDigests(42U, ram, scratchpad, vram, spu_ram, pcm).spu_ram != base.spu_ram);
    spu_ram[5] ^= 0x20U;

    pcm[2] = 301;
    CHECK(ComputeVBlankDigests(42U, ram, scratchpad, vram, spu_ram, pcm).audio_pcm !=
          base.audio_pcm);
}

void TestFormatDigestLine()
{
    const VBlankDigests sample{
        .frame = 7U,
        .ram = 0x0123456789abcdefULL,
        .scratchpad = 0x0000000000000001ULL,
        .vram = 0xfedcba9876543210ULL,
        .spu_ram = 0x0ULL,
        .audio_pcm = 0xcbf29ce484222325ULL,
    };
    const std::string line = FormatDigestLine(sample);
    CHECK(line == "7\t0123456789abcdef\t0000000000000001\tfedcba9876543210\t0000000000000000\t"
                  "cbf29ce484222325\n");
}

void TestParseDigestLogOption()
{
    std::string prog = "bof3";
    std::string flag = "--digest-log";
    std::string path = "/tmp/digests.tsv";
    std::array<char*, 3> argv = {prog.data(), flag.data(), path.data()};
    const Options opts = ParseOptions(static_cast<int>(argv.size()), argv.data());
    CHECK(opts.digest_log == "/tmp/digests.tsv");
}

} // namespace
} // namespace engine::test

int main()
{
    engine::test::TestFnv1a64Vectors();
    engine::test::TestComputeAndEmptyDigests();
    engine::test::TestMutationSensitivity();
    engine::test::TestFormatDigestLine();
    engine::test::TestParseDigestLogOption();
    return engine::test::g_failures == 0 ? 0 : 1;
}
