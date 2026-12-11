#include "psx/snapshot.h"

#include "core/arena.h"
#include "core/codec.h"
#include "core/rewind.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <span>
#include <vector>

#define CHECK(...) ::psx::test::Check((__VA_ARGS__), #__VA_ARGS__, __FILE__, __LINE__)

namespace psx::test
{
using core::CLZ4DeltaCodec;
using core::RewindBuffer;
using core::RewindConfig;
using core::XorRleDecode;
using core::XorRleEncode;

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

std::vector<std::uint8_t> MakeBytes(std::size_t n, std::uint32_t s)
{
    std::vector<std::uint8_t> out(n);
    for (std::uint8_t& b : out)
    {
        s = (s * 1664525U) + 1013904223U;
        b = static_cast<std::uint8_t>(s >> 24U);
    }
    return out;
}

void TestCorruption(const std::vector<std::uint8_t>& blob, SnapshotReader& r)
{
    if (blob.size() < 112U)
    {
        CHECK(blob.size() >= 112U);
        return;
    }
    auto bad_magic = blob;
    bad_magic[0] ^= 1U;
    auto legacy_v1 = blob;
    const std::uint32_t legacy_crc = 0U;
    std::memcpy(legacy_v1.data() + 28U, &legacy_crc, 4U);
    auto bad_crc = blob;
    bad_crc[28U] ^= 1U;
    auto bad_payload = blob;
    bad_payload[blob.size() - 1U] ^= 0xFFU;
    auto trailing = blob;
    trailing.push_back(0xAAU);
    auto dup = blob;
    std::memcpy(dup.data() + 108U, kChunkRam.bytes.data(), 4U);
    CHECK(r.Header().payload_crc32 != 0U &&
          SnapshotReader::Open(legacy_v1, r) == SnapshotError::Ok &&
          SnapshotReader::Open(bad_crc, r) == SnapshotError::InvalidPayload &&
          SnapshotReader::Open(bad_payload, r) == SnapshotError::InvalidPayload &&
          SnapshotReader::Open(std::span<const std::uint8_t>(blob).first(31U), r) ==
              SnapshotError::TruncatedHeader &&
          SnapshotReader::Open(bad_magic, r) == SnapshotError::BadMagic &&
          SnapshotReader::Open(trailing, r) == SnapshotError::TrailingData &&
          SnapshotReader::Open(std::span<const std::uint8_t>(blob).first(blob.size() - 10U), r) ==
              SnapshotError::TruncatedChunk &&
          SnapshotReader::Open(dup, r) == SnapshotError::DuplicateChunk);
}

void TestChunksAndCorruption()
{
    struct ImgsPod
    {
        std::uint32_t entry = 7U;
        std::uint32_t count = 3U;
    };

    const std::array<ChunkId, 9> ids = {kChunkRam, kChunkScratch, kChunkVram,  kChunkGpu, kChunkSpu,
                                        kChunkCd,  kChunkKernel,  kChunkCoros, kChunkMeta};
    SnapshotWriter w(123456789ULL, 5U);
    for (std::size_t i = 0; i < ids.size(); ++i)
    {
        const auto p = MakeBytes(64U + (i * 37U), static_cast<std::uint32_t>(100U + i));
        CHECK(w.AddChunk(ids[i], p, static_cast<std::uint32_t>(i + 1U)) == SnapshotError::Ok);
    }
    CHECK(w.AddPod(kChunkImages, ImgsPod{}, 2U) == SnapshotError::Ok);
    const auto blob = w.Finish();
    SnapshotReader r;
    ImgsPod pod{};
    std::uint32_t ver = 0;
    CHECK(SnapshotReader::Open(blob, r) == SnapshotError::Ok &&
          r.Header().vsync_count == 123456789ULL && r.Chunks().size() == 10U &&
          r.ReadPod(kChunkImages, pod, &ver) && ver == 2U && pod.entry == 7U && pod.count == 3U);
    for (std::size_t i = 0; i < ids.size(); ++i)
    {
        const auto want = MakeBytes(64U + (i * 37U), static_cast<std::uint32_t>(100U + i));
        const auto v = r.FindChunk(ids[i]);
        CHECK(v && v->data.size() == want.size() &&
              std::memcmp(v->data.data(), want.data(), want.size()) == 0);
    }
    TestCorruption(blob, r);
}

void TestXorRle()
{
    auto rt = [](std::span<const std::uint8_t> a, std::span<const std::uint8_t> b)
    {
        std::vector<std::uint8_t> d;
        std::vector<std::uint8_t> o;
        CHECK(XorRleEncode(a, b, d) && d.size() <= a.size() + 5U && XorRleDecode(a, d, o) &&
              std::memcmp(o.data(), b.data(), b.size()) == 0 && XorRleDecode(b, d, o) &&
              std::memcmp(o.data(), a.data(), a.size()) == 0);
        return d.size();
    };
    constexpr std::size_t kFrame = std::size_t{3} * 1024U * 1024U;
    const auto base = MakeBytes(kFrame, 1337U);
    auto sparse = base;
    for (std::size_t i = 0; i < 500U; ++i)
    {
        sparse[(i * 4093U) + 17U] ^= 0x5AU;
    }
    CHECK(rt(base, base) == 5U && rt(base, sparse) < kFrame / 20U);
    (void)rt(MakeBytes(8192U, 101U), MakeBytes(8192U, 202U));
    const std::vector<std::uint8_t> s(4U, 0U);
    std::vector<std::uint8_t> o;
    CHECK(!XorRleEncode(s, std::vector<std::uint8_t>(5U, 0U), o) &&
          !XorRleDecode(s, std::array<std::uint8_t, 2>{0x7FU, 0x01U}, o) &&
          !XorRleDecode(s, std::array<std::uint8_t, 1>{0x07U}, o) &&
          !XorRleDecode(s, std::array<std::uint8_t, 3>{0x83U, 0xAAU, 0xBBU}, o));
}

void RunRewind(std::size_t budget, std::size_t pushes, bool evict)
{
    RewindBuffer buf(RewindConfig{.max_memory_bytes = budget, .keyframe_interval = 4U});
    std::vector<std::vector<std::uint8_t>> hist;
    auto frame = MakeBytes(4096U, 55U);
    for (std::size_t i = 0; i < pushes; ++i)
    {
        frame[(i * 97U) % 4096U] ^= static_cast<std::uint8_t>((i + 1U) * 13U);
        hist.push_back(frame);
        CHECK(buf.Push(1000ULL + i, frame) && buf.MemoryBytes() <= budget);
    }
    const std::size_t kept = buf.Size();
    CHECK(evict ? (kept >= 5U && kept < pushes && buf.GopCount() >= 2U)
                : (kept == pushes && buf.GopCount() == 4U && buf.MemoryBytes() < pushes * 2048U));
    std::uint64_t vs = 0;
    for (std::size_t k = 0; k < kept; ++k)
    {
        const std::size_t idx = pushes - 1U - k;
        CHECK(buf.Pop(vs, frame) && vs == 1000ULL + idx && frame == hist[idx]);
    }
    CHECK(!buf.CanRewind() && buf.MemoryBytes() == 0U);
    buf.Clear();
    CHECK(core::SharedScratchUserCount() == 0U);
}

void TestLz4DeltaCodec()
{
    CLZ4DeltaCodec codec;
    constexpr std::size_t kFrame = std::size_t{256U} * 1024U;
    const auto base = MakeBytes(kFrame, 42U);
    auto sparse = base;
    for (std::size_t i = 0; i < 64U; ++i)
    {
        sparse[(i * 1021U) + 13U] ^= 0xA5U;
    }
    std::vector<std::uint8_t> encoded;
    std::vector<std::uint8_t> decoded;
    CHECK(codec.Encode(base, sparse, encoded));
    CHECK(encoded.size() < kFrame / 20U);
    CHECK(encoded.capacity() <= encoded.size() * 2U);
    CHECK(codec.Decode(base, encoded, decoded));
    CHECK(decoded == sparse);

    std::vector<std::uint8_t> identical;
    CHECK(codec.Encode(base, base, identical));
    CHECK(identical.size() < kFrame / 100U);
    CHECK(identical.capacity() <= identical.size() * 2U);
    CHECK(codec.Decode(base, identical, decoded));
    CHECK(decoded == base);

    const std::vector<std::uint8_t> wrong_sz(kFrame - 1U, 0U);
    std::vector<std::uint8_t> bad_out;
    CHECK(!codec.Encode(base, wrong_sz, bad_out));
    const std::array<std::uint8_t, 3> too_short = {0U, 0U, 0U};
    CHECK(!codec.Decode(base, too_short, decoded));
    if (encoded.empty())
    {
        CHECK(!encoded.empty());
        return;
    }
    auto bad_hdr = encoded;
    bad_hdr[0] ^= 0xFFU;
    CHECK(!codec.Decode(base, bad_hdr, decoded));

    const std::array<std::uint8_t, 5> huge_lz4 = {0xFFU, 0xFFU, 0xFFU, 0x7FU, 0x00U};
    std::vector<std::uint8_t> raw_out;
    CHECK(!CLZ4DeltaCodec::Decompress(huge_lz4, raw_out));
}
}

int RunSnapshotTest()
{
    TestChunksAndCorruption();
    TestXorRle();
    TestLz4DeltaCodec();
    RunRewind(std::size_t{1024} * 1024U, 14U, false);
    RunRewind(10000U, 30U, true);
    return g_failures == 0 ? 0 : 1;
}
}
