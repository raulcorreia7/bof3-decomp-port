#include "psx/arena.h"

#include "core/endian.h"
#include "core/hash.h"
#include "engine/digest_log.h"
#include "engine/images.h"
#include "engine/options.h"
#include "platform/platform.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <span>
#include <string>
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

void WritePtr(std::uint8_t* dst, const void* ptr)
{
    const auto val = reinterpret_cast<std::uintptr_t>(ptr);
    std::memcpy(dst, &val, sizeof(val));
}

void PopulateExternalScratchpad(std::uint8_t* ext_sp, const psx::MemoryArenas& arenas,
                                std::uint32_t guest_addr, const void* self_ptr)
{
    constexpr std::size_t kHostAreaLoadOff = 0x10U;
#if CORE_PTR32
    constexpr std::size_t kHostSelfOff = 0x44U;
    constexpr std::size_t kHostTailLastOff = 0x3FFU;
#else
    constexpr std::size_t kHostSelfOff = 0x48U;
    constexpr std::size_t kHostTailLastOff = 0x407U;
#endif
    ext_sp[0x00U] = 0x5AU;
    WritePtr(ext_sp + kHostAreaLoadOff, arenas.Resolve(guest_addr));
    WritePtr(ext_sp + kHostSelfOff, self_ptr);
    ext_sp[kHostTailLastOff] = 0xE7U;
}

void TestCanonicalScratchpadNormalizesHostPointers()
{
    constexpr std::uint32_t kMapBundleTestAddr = 0x80104123U;
    constexpr std::size_t kSelfOffset = 0x40U;
#if CORE_PTR32
    constexpr std::size_t kHostSelfOff = 0x44U;
#else
    constexpr std::size_t kHostSelfOff = 0x48U;
#endif

    std::vector<std::uint8_t> slab_a(psx::kArenaTotalBytes, 0U);
    std::vector<std::uint8_t> slab_b(psx::kArenaTotalBytes, 0U);
    alignas(16) std::array<std::uint8_t, psx::kArenaScratchpadBytes + psx::kArenaAlign> ext_sp_a{};
    alignas(16) std::array<std::uint8_t, psx::kArenaScratchpadBytes + psx::kArenaAlign> ext_sp_b{};

    std::array<std::uint8_t, 128> res_a1{};
    std::array<std::uint8_t, 128> res_b1{};
    const std::array<StateRegion, 1> regions_a{{{res_a1.data(), res_a1.size()}}};
    const std::array<StateRegion, 1> regions_b{{{res_b1.data(), res_b1.size()}}};

    psx::MemoryArenas* const prev = psx::SetActiveArenas(nullptr);

    psx::BindDefaultArenas(slab_a.data(), ext_sp_a.data());
    psx::MemoryArenas& def = *psx::ActiveArenas();
    PopulateExternalScratchpad(ext_sp_a.data(), def, kMapBundleTestAddr,
                               res_a1.data() + kSelfOffset);
    std::array<std::uint8_t, psx::kArenaScratchpadBytes> canon_a{};
    const std::span<const std::uint8_t> view_a = CanonicalScratchpadView(def, regions_a, canon_a);
    CHECK(view_a.size() == psx::kArenaScratchpadBytes);
    CHECK(core::ReadLe32(view_a.data() + 0x10U) == kMapBundleTestAddr);
    CHECK(view_a[0x3FFU] == 0xE7U);

    psx::BindDefaultArenas(slab_b.data(), ext_sp_b.data());
    PopulateExternalScratchpad(ext_sp_b.data(), def, kMapBundleTestAddr,
                               res_b1.data() + kSelfOffset);
    std::array<std::uint8_t, psx::kArenaScratchpadBytes> canon_b{};
    const std::span<const std::uint8_t> view_b = CanonicalScratchpadView(def, regions_b, canon_b);
    CHECK(std::ranges::equal(view_a, view_b));

    WritePtr(ext_sp_b.data() + kHostSelfOff, res_b1.data() + kSelfOffset + 1U);
    std::array<std::uint8_t, psx::kArenaScratchpadBytes> canon_mut{};
    CHECK(!std::ranges::equal(view_a, CanonicalScratchpadView(def, regions_b, canon_mut)));

    const std::array<std::uint8_t, 5> raw_bytes{0x11U, 0x22U, 0x33U, 0x44U, 0xAAU};
    std::memcpy(ext_sp_b.data() + 0x10U, raw_bytes.data(), raw_bytes.size());
    std::array<std::uint8_t, psx::kArenaScratchpadBytes> canon_raw_lo{};
    CHECK(core::ReadLe32(CanonicalScratchpadView(def, regions_b, canon_raw_lo).data() + 0x10U) ==
          0x44332211U);

    psx::BindDefaultArenas(nullptr, nullptr);
    psx::SetActiveArenas(prev);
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
    engine::test::TestCanonicalScratchpadNormalizesHostPointers();
    return engine::test::g_failures == 0 ? 0 : 1;
}
