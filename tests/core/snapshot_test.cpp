#include "core/snapshot.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <span>
#include <string_view>
#include <vector>

#define CHECK(expr) ::bof3::test::Check((expr), #expr, __FILE__, __LINE__)

namespace bof3::test {
namespace {
int g_failures = 0;

void Check(bool ok, const char* what, const char* file, int line) {
    if (ok) {
        return;
    }
    std::fprintf(stderr, "%s:%d: FAILED: %s\n", file, line, what);
    ++g_failures;
}

std::uint32_t NextRng(std::uint32_t& state) {
    state ^= state << 13U;
    state ^= state >> 17U;
    state ^= state << 5U;
    return state;
}

std::vector<std::uint8_t> MakeRandomBytes(std::size_t size, std::uint32_t seed) {
    std::vector<std::uint8_t> out(size);
    std::uint32_t rng = seed;
    for (std::uint8_t& byte : out) {
        byte = static_cast<std::uint8_t>(NextRng(rng) & 0xFFU);
    }
    return out;
}

void WriteLe32(std::vector<std::uint8_t>& buf, std::size_t offset, std::uint32_t value) {
    buf[offset] = static_cast<std::uint8_t>(value & 0xFFU);
    buf[offset + 1] = static_cast<std::uint8_t>((value >> 8U) & 0xFFU);
    buf[offset + 2] = static_cast<std::uint8_t>((value >> 16U) & 0xFFU);
    buf[offset + 3] = static_cast<std::uint8_t>((value >> 24U) & 0xFFU);
}

void UpdateHeaderCrc(std::vector<std::uint8_t>& blob) {
    const auto payload = std::span<const std::uint8_t>(blob).subspan(kSnapshotHeaderSize);
    WriteLe32(blob, 28, ComputeCrc32(payload));
}

struct ImageStatePod {
    std::uint32_t active_entry_image = 0;
    std::uint32_t loaded_count = 0;
    std::array<std::uint32_t, 8> overlay_slots{};
};

void TestCrc32Vectors() {
    const std::vector<std::uint8_t> empty;
    CHECK(ComputeCrc32(empty) == 0x00000000U);

    constexpr std::string_view kCheckInput = "123456789";
    std::vector<std::uint8_t> bytes(kCheckInput.size());
    std::memcpy(bytes.data(), kCheckInput.data(), kCheckInput.size());
    CHECK(ComputeCrc32(bytes) == 0xCBF43926U);
}

void VerifyTenChunksReader(const SnapshotReader& reader, std::span<const ChunkId> ids,
                           std::span<const std::vector<std::uint8_t>> payloads) {
    for (std::size_t i = 0; i < ids.size(); ++i) {
        if (ids[i] == kChunkImages) {
            ImageStatePod decoded{};
            std::uint32_t version = 0;
            CHECK(reader.ReadPod(kChunkImages, decoded, &version));
            CHECK(version == 2U);
            CHECK(decoded.active_entry_image == 7U);
            CHECK(decoded.loaded_count == 3U);
            CHECK(decoded.overlay_slots[2] == 9U);
            continue;
        }
        const auto view = reader.FindChunk(ids[i]);
        CHECK(view.has_value());
        if (view.has_value()) {
            CHECK(view->version == static_cast<std::uint32_t>(i + 1U));
            CHECK(view->data.size() == payloads[i].size());
            CHECK(std::memcmp(view->data.data(), payloads[i].data(), payloads[i].size()) == 0);
        }
    }
}

void TestAllTenChunksRoundTrip() {
    const std::array<ChunkId, 10> ids = {
        kChunkRam, kChunkScratch, kChunkVram,  kChunkGpu,    kChunkSpu,
        kChunkCd,  kChunkKernel,  kChunkCoros, kChunkImages, kChunkMeta,
    };
    const ImageStatePod imgs{
        .active_entry_image = 7U,
        .loaded_count = 3U,
        .overlay_slots = {1U, 4U, 9U, 0U, 0U, 0U, 0U, 0U},
    };

    SnapshotWriter writer(123456789ULL, 0x00000005U);
    std::array<std::vector<std::uint8_t>, 10> payloads;
    for (std::size_t i = 0; i < ids.size(); ++i) {
        if (ids[i] == kChunkImages) {
            CHECK(writer.AddPod(kChunkImages, imgs, 2U) == SnapshotError::Ok);
            continue;
        }
        payloads[i] = MakeRandomBytes(64U + (i * 37U), static_cast<std::uint32_t>(100U + i));
        CHECK(writer.AddChunk(ids[i], payloads[i], static_cast<std::uint32_t>(i + 1U)) ==
              SnapshotError::Ok);
    }
    CHECK(writer.ChunkCount() == 10U);

    const std::vector<std::uint8_t> blob = writer.Finish();
    SnapshotReader reader;
    CHECK(SnapshotReader::Open(blob, reader) == SnapshotError::Ok);
    CHECK(reader.Header().format_version == kSnapshotFormatVersion);
    CHECK(reader.Header().flags == 0x00000005U);
    CHECK(reader.Header().vsync_count == 123456789ULL);
    CHECK(reader.Header().chunk_count == 10U);
    CHECK(reader.Chunks().size() == 10U);
    VerifyTenChunksReader(reader, ids, payloads);
    CHECK(!reader.FindChunk(MakeChunkId('N', 'O', 'P', 'E')).has_value());
}

void TestSnapshotArchiveRoundTrip() {
    SnapshotArchive archive(42ULL, 0x10U);
    const std::vector<std::uint8_t> ram = MakeRandomBytes(512U, 77U);
    const std::vector<std::uint8_t> meta = {'U', 'S', 'A', '\0'};
    CHECK(archive.AddChunk(kChunkRam, ram, 1U) == SnapshotError::Ok);
    CHECK(archive.AddChunk(kChunkMeta, meta, 3U) == SnapshotError::Ok);
    CHECK(archive.AddChunk(kChunkRam, ram, 1U) == SnapshotError::DuplicateChunk);

    std::vector<std::uint8_t> bytes;
    CHECK(archive.Serialize(bytes) == SnapshotError::Ok);

    SnapshotArchive parsed;
    CHECK(SnapshotArchive::Parse(bytes, parsed) == SnapshotError::Ok);
    CHECK(parsed.Header().vsync_count == 42ULL);
    CHECK(parsed.Header().flags == 0x10U);
    CHECK(parsed.Chunks().size() == 2U);
    const SnapshotChunk* parsed_ram = parsed.FindChunk(kChunkRam);
    CHECK(parsed_ram != nullptr && parsed_ram->data == ram);
    const SnapshotChunk* parsed_meta = parsed.FindChunk(kChunkMeta);
    CHECK(parsed_meta != nullptr && parsed_meta->version == 3U && parsed_meta->data == meta);

    SnapshotWriter empty_writer(0ULL, 0U);
    const std::vector<std::uint8_t> empty_blob = empty_writer.Finish();
    SnapshotReader empty_reader;
    CHECK(SnapshotReader::Open(empty_blob, empty_reader) == SnapshotError::Ok);
    CHECK(empty_reader.Chunks().empty());
}

std::vector<std::uint8_t> MakeSampleSnapshot() {
    SnapshotWriter writer(999ULL, 1U);
    const std::vector<std::uint8_t> ram = MakeRandomBytes(128U, 11U);
    const std::vector<std::uint8_t> vram = MakeRandomBytes(64U, 22U);
    CHECK(writer.AddChunk(kChunkRam, ram, 1U) == SnapshotError::Ok);
    CHECK(writer.AddChunk(kChunkVram, vram, 1U) == SnapshotError::Ok);
    return writer.Finish();
}

void TestHeaderAndCrcCorruption() {
    const std::vector<std::uint8_t> valid = MakeSampleSnapshot();
    SnapshotReader reader;

    CHECK(SnapshotReader::Open({}, reader) == SnapshotError::TruncatedHeader);
    CHECK(SnapshotReader::Open(std::span<const std::uint8_t>(valid).first(31U), reader) ==
          SnapshotError::TruncatedHeader);

    std::vector<std::uint8_t> bad_magic = valid;
    bad_magic[0] = 'X';
    CHECK(SnapshotReader::Open(bad_magic, reader) == SnapshotError::BadMagic);

    std::vector<std::uint8_t> bad_version = valid;
    WriteLe32(bad_version, 8, 99U);
    CHECK(SnapshotReader::Open(bad_version, reader) == SnapshotError::UnsupportedVersion);

    std::vector<std::uint8_t> flipped = valid;
    flipped[kSnapshotHeaderSize + kSnapshotChunkHeaderSize + 10U] ^= 0x01U;
    CHECK(SnapshotReader::Open(flipped, reader) == SnapshotError::CrcMismatch);

    std::vector<std::uint8_t> too_many = valid;
    WriteLe32(too_many, 24, kMaxSnapshotChunkCount + 1U);
    CHECK(SnapshotReader::Open(too_many, reader) == SnapshotError::TooManyChunks);
}

void TestChunkFramingCorruption() {
    const std::vector<std::uint8_t> valid = MakeSampleSnapshot();
    SnapshotReader reader;

    const auto trunc_header = std::span<const std::uint8_t>(valid).first(kSnapshotHeaderSize + 6U);
    CHECK(SnapshotReader::Open(trunc_header, reader) == SnapshotError::TruncatedChunk);

    std::vector<std::uint8_t> trunc_body(valid.begin(), valid.end() - 10);
    UpdateHeaderCrc(trunc_body);
    CHECK(SnapshotReader::Open(trunc_body, reader) == SnapshotError::TruncatedChunk);

    std::vector<std::uint8_t> oversized = valid;
    WriteLe32(oversized, kSnapshotHeaderSize + 4U, 0xFFFFFFFFU);
    UpdateHeaderCrc(oversized);
    CHECK(SnapshotReader::Open(oversized, reader) == SnapshotError::OversizedChunk);

    std::vector<std::uint8_t> trailing = valid;
    trailing.push_back(0xAAU);
    UpdateHeaderCrc(trailing);
    CHECK(SnapshotReader::Open(trailing, reader) == SnapshotError::TrailingData);

    std::vector<std::uint8_t> dup = valid;
    const std::size_t second_chunk_offset = kSnapshotHeaderSize + kSnapshotChunkHeaderSize + 128U;
    std::memcpy(dup.data() + second_chunk_offset, kChunkRam.bytes.data(), 4U);
    UpdateHeaderCrc(dup);
    CHECK(SnapshotReader::Open(dup, reader) == SnapshotError::DuplicateChunk);

    CHECK(!SnapshotErrorString(SnapshotError::Ok).empty());
    CHECK(!SnapshotErrorString(SnapshotError::CrcMismatch).empty());
    CHECK(!SnapshotErrorString(SnapshotError::OversizedChunk).empty());
    CHECK(!SnapshotErrorString(SnapshotError::DuplicateChunk).empty());
}

void VerifyXorRleRoundTrip(std::span<const std::uint8_t> base, std::span<const std::uint8_t> target,
                           std::vector<std::uint8_t>& out_delta) {
    CHECK(XorRleEncode(base, target, out_delta));
    const std::size_t bound = base.empty() ? 0U : base.size() + 5U;
    CHECK(out_delta.size() <= bound);

    std::vector<std::uint8_t> reconstructed;
    CHECK(XorRleDecode(base, out_delta, reconstructed));
    CHECK(reconstructed.size() == target.size());
    if (!target.empty()) {
        CHECK(std::memcmp(reconstructed.data(), target.data(), target.size()) == 0);
    }

    std::vector<std::uint8_t> reversed;
    CHECK(XorRleDecode(target, out_delta, reversed));
    CHECK(reversed.size() == base.size());
    if (!base.empty()) {
        CHECK(std::memcmp(reversed.data(), base.data(), base.size()) == 0);
    }
}

void TestXorRleCompressionAndBounds() {
    constexpr std::size_t kPs1FrameBytes = 3U * 1024U * 1024U;
    const std::vector<std::uint8_t> base = MakeRandomBytes(kPs1FrameBytes, 1337U);
    std::vector<std::uint8_t> delta;

    VerifyXorRleRoundTrip(base, base, delta);
    CHECK(delta.size() == 5U);

    std::vector<std::uint8_t> sparse = base;
    for (std::size_t i = 0; i < 500U; ++i) {
        const std::size_t pos = (i * 4093U) + 17U;
        sparse[pos] ^= 0x5AU;
        sparse[pos + 1U] ^= 0xA5U;
        sparse[pos + 2U] ^= 0x3CU;
        sparse[pos + 3U] ^= 0xC3U;
    }
    VerifyXorRleRoundTrip(base, sparse, delta);
    CHECK(delta.size() < kPs1FrameBytes / 20U);

    const std::vector<std::uint8_t> rand_a = MakeRandomBytes(8192U, 101U);
    const std::vector<std::uint8_t> rand_b = MakeRandomBytes(8192U, 202U);
    VerifyXorRleRoundTrip(rand_a, rand_b, delta);
    CHECK(delta.size() <= rand_a.size() + 5U);
}

void TestXorRleEdgeCasesAndCorruption() {
    std::vector<std::uint8_t> delta;
    const std::array<std::size_t, 11> sizes = {0U,   1U,   2U,   3U,    7U,   13U,
                                               126U, 127U, 128U, 1023U, 4097U};
    for (const std::size_t sz : sizes) {
        const std::vector<std::uint8_t> a = MakeRandomBytes(sz, static_cast<std::uint32_t>(sz + 1));
        std::vector<std::uint8_t> b = a;
        for (std::size_t i = 0; i < sz; i += 3U) {
            b[i] ^= 0xFFU;
        }
        VerifyXorRleRoundTrip(a, a, delta);
        VerifyXorRleRoundTrip(a, b, delta);
    }

    const std::vector<std::uint8_t> small(4U, 0U);
    const std::vector<std::uint8_t> larger(5U, 0U);
    CHECK(!XorRleEncode(small, larger, delta));

    std::vector<std::uint8_t> out;
    const std::vector<std::uint8_t> trunc_ext = {0x7FU, 0x01U};
    CHECK(!XorRleDecode(small, trunc_ext, out));

    const std::vector<std::uint8_t> zero_ext = {0x7FU, 0x00U, 0x00U, 0x00U, 0x00U};
    CHECK(!XorRleDecode(small, zero_ext, out));

    const std::vector<std::uint8_t> overrun = {0x07U};
    CHECK(!XorRleDecode(small, overrun, out));

    const std::vector<std::uint8_t> underrun = {0x01U};
    CHECK(!XorRleDecode(small, underrun, out));

    const std::vector<std::uint8_t> trunc_lit = {0x83U, 0xAAU, 0xBBU};
    CHECK(!XorRleDecode(small, trunc_lit, out));
}

std::vector<std::uint8_t> MutateFrame(std::vector<std::uint8_t> frame, std::size_t step) {
    if (frame.size() <= 16U) {
        return frame;
    }
    const std::size_t base_offset = (step * 97U) % (frame.size() - 16U);
    for (std::size_t i = 0; i < 16U; ++i) {
        frame[base_offset + i] ^= static_cast<std::uint8_t>(((step + 1U) * 13U) + i);
    }
    return frame;
}

void TestRewindBufferPushPopAcrossGops() {
    RewindBuffer buffer(RewindConfig{.max_memory_bytes = 1024U * 1024U, .keyframe_interval = 4U});
    CHECK(!buffer.CanRewind());
    CHECK(buffer.Size() == 0U);
    CHECK(buffer.MemoryBytes() == 0U);

    std::uint64_t dummy_vsync = 0;
    std::vector<std::uint8_t> dummy_bytes;
    CHECK(!buffer.Pop(dummy_vsync, dummy_bytes));

    std::vector<std::vector<std::uint8_t>> history;
    std::vector<std::uint8_t> current = MakeRandomBytes(4096U, 55U);
    for (std::size_t i = 0; i < 14U; ++i) {
        if (i > 0U) {
            current = MutateFrame(current, i);
        }
        history.push_back(current);
        CHECK(buffer.Push(1000ULL + i, current));
    }

    CHECK(buffer.CanRewind());
    CHECK(buffer.Size() == 14U);
    CHECK(buffer.GopCount() == 4U);
    CHECK(buffer.MemoryBytes() < 14U * 4096U / 2U);

    for (std::size_t i = 14U; i > 0U; --i) {
        std::uint64_t vsync = 0;
        std::vector<std::uint8_t> out;
        CHECK(buffer.Pop(vsync, out));
        CHECK(vsync == 1000ULL + (i - 1U));
        CHECK(out == history[i - 1U]);
    }
    CHECK(!buffer.CanRewind());
    CHECK(buffer.Size() == 0U);
    CHECK(buffer.MemoryBytes() == 0U);
}

void TestRewindBufferGopEvictionUnderTightBudget() {
    constexpr std::size_t kFrameSize = 4096U;
    constexpr std::size_t kBudget = 10000U;
    RewindBuffer buffer(RewindConfig{.max_memory_bytes = kBudget, .keyframe_interval = 4U});

    std::vector<std::vector<std::uint8_t>> history;
    std::vector<std::uint8_t> current = MakeRandomBytes(kFrameSize, 909U);
    for (std::size_t i = 0; i < 30U; ++i) {
        if (i > 0U) {
            current = MutateFrame(current, i);
        }
        history.push_back(current);
        CHECK(buffer.Push(500ULL + i, current));
        CHECK(buffer.MemoryBytes() <= kBudget);
    }

    const std::size_t retained = buffer.Size();
    CHECK(retained >= 5U && retained < 30U);
    CHECK(buffer.GopCount() >= 2U);

    for (std::size_t k = 0; k < retained; ++k) {
        const std::size_t expected_idx = 30U - 1U - k;
        std::uint64_t vsync = 0;
        std::vector<std::uint8_t> out;
        CHECK(buffer.Pop(vsync, out));
        CHECK(vsync == 500ULL + expected_idx);
        CHECK(out == history[expected_idx]);
    }
    CHECK(!buffer.CanRewind());
}

void TestRewindBufferInterleavedAndEdgeCases() {
    RewindBuffer buffer(RewindConfig{.max_memory_bytes = 20000U, .keyframe_interval = 3U});
    std::vector<std::uint8_t> f0 = MakeRandomBytes(1024U, 1U);
    std::vector<std::uint8_t> f1 = MutateFrame(f0, 1U);
    std::vector<std::uint8_t> f2 = MutateFrame(f1, 2U);
    std::vector<std::uint8_t> f3 = MakeRandomBytes(2048U, 3U);

    CHECK(buffer.Push(10ULL, f0));
    CHECK(buffer.Push(11ULL, f1));
    CHECK(buffer.Push(12ULL, f2));
    CHECK(buffer.Push(13ULL, f3));

    std::uint64_t vsync = 0;
    std::vector<std::uint8_t> out;
    CHECK(buffer.Pop(vsync, out) && vsync == 13ULL && out == f3);
    CHECK(buffer.Pop(vsync, out) && vsync == 12ULL && out == f2);

    std::vector<std::uint8_t> f2_branch = MutateFrame(f1, 99U);
    CHECK(buffer.Push(20ULL, f2_branch));
    CHECK(buffer.Size() == 3U);
    CHECK(buffer.Pop(vsync, out) && vsync == 20ULL && out == f2_branch);
    CHECK(buffer.Pop(vsync, out) && vsync == 11ULL && out == f1);
    CHECK(buffer.Pop(vsync, out) && vsync == 10ULL && out == f0);

    const std::vector<std::uint8_t> too_big(20001U, 0x42U);
    CHECK(!buffer.Push(30ULL, too_big));
    CHECK(buffer.Size() == 0U);

    CHECK(buffer.Push(31ULL, f0));
    buffer.Clear();
    CHECK(!buffer.CanRewind() && buffer.Size() == 0U && buffer.MemoryBytes() == 0U);
}

}
}

int main() {
    bof3::test::TestCrc32Vectors();
    bof3::test::TestAllTenChunksRoundTrip();
    bof3::test::TestSnapshotArchiveRoundTrip();
    bof3::test::TestHeaderAndCrcCorruption();
    bof3::test::TestChunkFramingCorruption();
    bof3::test::TestXorRleCompressionAndBounds();
    bof3::test::TestXorRleEdgeCasesAndCorruption();
    bof3::test::TestRewindBufferPushPopAcrossGops();
    bof3::test::TestRewindBufferGopEvictionUnderTightBudget();
    bof3::test::TestRewindBufferInterleavedAndEdgeCases();

    if (bof3::test::g_failures != 0) {
        return 1;
    }
    std::printf("snapshot tests: all passed\n");
    return 0;
}
