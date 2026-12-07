#include "utils/bits.h"
#include "utils/crc32.h"
#include "utils/endian.h"
#include "utils/fs.h"
#include "utils/strings.h"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <ios>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#define CHECK(expr) ::bof3::test::Check((expr), #expr, __FILE__, __LINE__)

namespace bof3::test {
inline int g_failures = 0;

inline void Check(bool ok, const char* what, const char* file, int line) {
    if (ok) {
        return;
    }
    std::fprintf(stderr, "%s:%d: FAILED: %s\n", file, line, what);
    ++g_failures;
}

namespace {

namespace fs = std::filesystem;
namespace u = bof3::utils;

constexpr std::array<std::uint8_t, 8> kSampleBytes = {
    0x01, 0x23, 0x45, 0x67, 0x89, 0xAB, 0xCD, 0xEF,
};

static_assert(u::ReadLe16(kSampleBytes.data()) == 0x2301U);
static_assert(u::ReadLe32(kSampleBytes.data()) == 0x67452301U);
static_assert(u::ReadLe64(kSampleBytes.data()) == 0xEFCDAB8967452301ULL);
static_assert(u::ReadBe16(kSampleBytes.data()) == 0x0123U);
static_assert(u::ReadBe32(kSampleBytes.data()) == 0x01234567U);
static_assert(u::ReadBe64(kSampleBytes.data()) == 0x0123456789ABCDEFULL);
static_assert(u::TryReadLe32(kSampleBytes, 4) == 0xEFCDAB89U);
static_assert(!u::TryReadLe32(kSampleBytes, 5).has_value());

static_assert(u::IsPowerOfTwo(1U));
static_assert(u::IsPowerOfTwo(16U));
static_assert(!u::IsPowerOfTwo(0U));
static_assert(!u::IsPowerOfTwo(6U));
static_assert(u::AlignUp(13U, 4U) == 16U);
static_assert(u::AlignDown(13U, 4U) == 12U);
static_assert(u::Clamp16(40000) == 32767);
static_assert(u::Clamp16(-40000) == -32768);
static_assert(u::SignExtend<4>(0xFU) == -1);
static_assert(u::SignExtend<12>(0x800U) == -2048);
static_assert(u::XorChecksum(kSampleBytes) ==
              (0x01U ^ 0x23U ^ 0x45U ^ 0x67U ^ 0x89U ^ 0xABU ^ 0xCDU ^ 0xEFU));

std::vector<std::uint8_t> AsBytes(std::string_view text) {
    std::vector<std::uint8_t> out;
    out.reserve(text.size());
    for (const char ch : text) {
        out.push_back(static_cast<std::uint8_t>(ch));
    }
    return out;
}

struct ScopedTempDir {
    fs::path path;

    ScopedTempDir() {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        std::error_code ec;
        path = fs::temp_directory_path(ec) / ("bof3-utils-test-" + std::to_string(stamp));
        fs::remove_all(path, ec);
        fs::create_directories(path, ec);
    }

    ~ScopedTempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }

    ScopedTempDir(const ScopedTempDir&) = delete;
    ScopedTempDir& operator=(const ScopedTempDir&) = delete;
};

void TestEndianRoundTrip() {
    std::array<std::uint8_t, 10> buf{};

    CHECK(u::TryWriteLe16(buf, 1, 0xCAFEU));
    CHECK(u::TryReadLe16(buf, 1) == 0xCAFEU);
    CHECK(buf[1] == 0xFEU && buf[2] == 0xCAU);

    CHECK(u::TryWriteBe16(buf, 1, 0xCAFEU));
    CHECK(u::TryReadBe16(buf, 1) == 0xCAFEU);
    CHECK(buf[1] == 0xCAU && buf[2] == 0xFEU);

    CHECK(u::TryWriteLe32(buf, 2, 0x12345678U));
    CHECK(u::TryReadLe32(buf, 2) == 0x12345678U);
    CHECK(u::ReadLe32(buf.data() + 2) == 0x12345678U);

    CHECK(u::TryWriteBe32(buf, 2, 0x12345678U));
    CHECK(u::TryReadBe32(buf, 2) == 0x12345678U);
    CHECK(u::ReadBe32(buf.data() + 2) == 0x12345678U);

    CHECK(u::TryWriteLe64(buf, 2, 0x0123456789ABCDEFULL));
    CHECK(u::TryReadLe64(buf, 2) == 0x0123456789ABCDEFULL);
    CHECK(u::ReadLe64(buf.data() + 2) == 0x0123456789ABCDEFULL);

    CHECK(u::TryWriteBe64(buf, 2, 0x0123456789ABCDEFULL));
    CHECK(u::TryReadBe64(buf, 2) == 0x0123456789ABCDEFULL);
    CHECK(u::ReadBe64(buf.data() + 2) == 0x0123456789ABCDEFULL);
}

void TestEndianBounds() {
    std::array<std::uint8_t, 4> buf = {0xAA, 0xBB, 0xCC, 0xDD};
    const std::size_t max_off = std::numeric_limits<std::size_t>::max();

    CHECK(!u::TryReadLe16(buf, 3).has_value());
    CHECK(!u::TryReadBe16(buf, 4).has_value());
    CHECK(!u::TryReadLe32(buf, 1).has_value());
    CHECK(!u::TryReadBe32(buf, max_off).has_value());
    CHECK(!u::TryReadLe64(buf, 0).has_value());
    CHECK(!u::TryReadBe64(buf, 0).has_value());

    CHECK(!u::TryWriteLe16(buf, 3, 0x1122U));
    CHECK(!u::TryWriteBe16(buf, max_off, 0x1122U));
    CHECK(!u::TryWriteLe32(buf, 1, 0x11223344U));
    CHECK(!u::TryWriteBe32(buf, 4, 0x11223344U));
    CHECK(!u::TryWriteLe64(buf, 0, 0x1122334455667788ULL));
    CHECK(!u::TryWriteBe64(buf, 0, 0x1122334455667788ULL));
    CHECK(buf[0] == 0xAA && buf[1] == 0xBB && buf[2] == 0xCC && buf[3] == 0xDD);
}

void TestBitsAlignAndClamp() {
    CHECK(u::IsPowerOfTwo(std::uint64_t{1} << 63U));
    CHECK(!u::IsPowerOfTwo(std::uint32_t{0xFFFFFFFFU}));

    CHECK(u::AlignUp(0U, 2048U) == 0U);
    CHECK(u::AlignUp(1U, 2048U) == 2048U);
    CHECK(u::AlignUp(2048U, 2048U) == 2048U);
    CHECK(u::AlignUp(2049U, 2048U) == 4096U);
    CHECK(u::AlignDown(4095U, 2048U) == 2048U);
    CHECK(u::AlignUp(100U, 0U) == 100U);
    CHECK(u::AlignDown(100U, 0U) == 100U);
    CHECK(u::AlignUp(2353U, 2352U) == 4704U);
    CHECK(u::AlignDown(2353U, 2352U) == 2352U);

    CHECK(u::Clamp16(0) == 0);
    CHECK(u::Clamp16(32767) == 32767);
    CHECK(u::Clamp16(32768) == 32767);
    CHECK(u::Clamp16(-32768) == -32768);
    CHECK(u::Clamp16(-32769) == -32768);
    CHECK(u::Clamp16(std::numeric_limits<int>::max()) == 32767);
    CHECK(u::Clamp16(std::numeric_limits<int>::min()) == -32768);
}

void TestBitsSignExtendAndXor() {
    CHECK(u::SignExtend<1>(0U) == 0);
    CHECK(u::SignExtend<1>(1U) == -1);
    CHECK(u::SignExtend<4>(0x07U) == 7);
    CHECK(u::SignExtend<4>(0x08U) == -8);
    CHECK(u::SignExtend<4>(0xFFU) == -1);
    CHECK(u::SignExtend<16>(0x7FFFU) == 32767);
    CHECK(u::SignExtend<16>(0x8000U) == -32768);
    CHECK(u::SignExtend<16>(0xFFFFU) == -1);
    CHECK(u::SignExtend<24>(0x800000U) == -8388608);
    CHECK(u::SignExtend<32>(0x80000000U) == std::numeric_limits<std::int32_t>::min());

    const std::array<std::uint8_t, 4> cancel = {0x5A, 0xA5, 0x5A, 0xA5};
    CHECK(u::XorChecksum({}) == 0U);
    CHECK(u::XorChecksum(cancel) == 0U);
    CHECK(u::XorChecksum(std::span<const std::uint8_t>(cancel).subspan(0, 2)) == 0xFFU);
}

void TestStringsCaseAndTrim() {
    CHECK(u::TrimAscii("").empty());
    CHECK(u::TrimAscii(" \t\r\n\v\f ").empty());
    CHECK(u::TrimAscii("  hello world \t\n") == "hello world");
    CHECK(u::TrimAscii("tight") == "tight");

    CHECK(u::LowerAscii("AbC-123_z!") == "abc-123_z!");
    CHECK(u::UpperAscii("AbC-123_z!") == "ABC-123_Z!");
    const std::string high_bytes = {'A', static_cast<char>(0x80), static_cast<char>(0xFF), 'z'};
    CHECK(u::LowerAscii(high_bytes)[1] == static_cast<char>(0x80));
    CHECK(u::UpperAscii(high_bytes)[2] == static_cast<char>(0xFF));

    CHECK(u::EqualsIgnoreCaseAscii("SLUS_004.22", "slus_004.22"));
    CHECK(!u::EqualsIgnoreCaseAscii("abc", "abcd"));
    CHECK(!u::EqualsIgnoreCaseAscii("abc", "abd"));
    CHECK(u::EqualsIgnoreCaseAscii("", ""));

    CHECK(u::StartsWithIgnoreCaseAscii("BOOT = cdrom:", "boot ="));
    CHECK(u::StartsWithIgnoreCaseAscii("abc", ""));
    CHECK(!u::StartsWithIgnoreCaseAscii("ab", "abc"));
    CHECK(!u::StartsWithIgnoreCaseAscii("xyz", "abc"));
}

void TestStringsSplitAndHex() {
    CHECK(u::SplitTrimmed("", ',').empty());
    CHECK(u::SplitTrimmed("  \t  ", ',').empty());

    const auto csv = u::SplitTrimmed(" , alpha , , beta , gamma , ", ',');
    CHECK(csv.size() == 3 && csv[0] == "alpha" && csv[1] == "beta" && csv[2] == "gamma");

    const auto chord = u::SplitTrimmed("  Ctrl + Shift + F5  ", '+');
    CHECK(chord.size() == 3 && chord[0] == "Ctrl" && chord[1] == "Shift" && chord[2] == "F5");

    const auto pad_chord = u::SplitTrimmed("L1 + R1", '+');
    CHECK(pad_chord.size() == 2 && pad_chord[0] == "L1" && pad_chord[1] == "R1");

    const auto with_empty = u::SplitTrimmed("A ++ B +", '+', false);
    CHECK(with_empty.size() == 4 && with_empty[0] == "A" && with_empty[1].empty() &&
          with_empty[2] == "B" && with_empty[3].empty());

    const std::array<std::uint8_t, 6> raw = {0x00, 0x0A, 0xDE, 0xAD, 0xBE, 0xEF};
    CHECK(u::HexEncode({}).empty());
    CHECK(u::HexEncode(raw) == "000adeadbeef");
    CHECK(u::HexEncode(raw, true) == "000ADEADBEEF");
}

void TestCrc32() {
    CHECK(u::Crc32({}) == 0x00000000U);

    const std::vector<std::uint8_t> vec = AsBytes("123456789");
    constexpr std::uint32_t kExpected = 0xCBF43926U;
    CHECK(u::Crc32(vec) == kExpected);

    const std::uint32_t part1 =
        u::Crc32Update(0U, std::span<const std::uint8_t>(vec).subspan(0, 4));
    const std::uint32_t combined =
        u::Crc32Update(part1, std::span<const std::uint8_t>(vec).subspan(4));
    CHECK(combined == kExpected);
    CHECK(u::Crc32Update(part1, {}) == part1);

    std::uint32_t incremental = 0;
    for (const std::uint8_t byte : vec) {
        incremental = u::Crc32Update(incremental, std::span<const std::uint8_t>(&byte, 1));
    }
    CHECK(incremental == kExpected);

    const std::array<std::uint8_t, 1> zero = {0x00};
    CHECK(u::Crc32(zero) == 0xD202EF8DU);
}

void TestFsAtomicAndRead() {
    const ScopedTempDir tmp;
    const fs::path nested = tmp.path / "a" / "b" / "data.bin";
    const std::vector<std::uint8_t> v1 = {0x00, 0x01, 0x02, 0xFF, 0xFE};
    const std::vector<std::uint8_t> v2 = {0x42, 0x43};

    std::string err;
    CHECK(u::WriteFileAtomic(nested, v1, &err));
    CHECK(err.empty());
    std::error_code ec;
    CHECK(!fs::exists(fs::path(nested.string() + ".tmp"), ec));
    CHECK(u::ReadFileBytes(nested, &err) == v1);

    CHECK(u::WriteFileAtomic(nested, v2, &err));
    CHECK(u::ReadFileBytes(nested, &err) == v2);

    CHECK(u::WriteFileAtomic(nested, {}, &err));
    const auto empty_read = u::ReadFileBytes(nested, &err);
    CHECK(empty_read.has_value() && empty_read->empty());

    CHECK(!u::ReadFileBytes(tmp.path / "missing.bin", &err).has_value() && !err.empty());
    err.clear();
    CHECK(!u::ReadFileBytes(tmp.path, &err).has_value() && !err.empty());
}

void TestFsParentDirAndBinaryOutput() {
    const ScopedTempDir tmp;
    std::string err;

    CHECK(u::EnsureParentDir("bare_filename.bin", &err));
    const fs::path stream_path = tmp.path / "out" / "sub" / "audio.bin";
    const std::array<std::uint8_t, 5> payload = {0x52, 0x49, 0x00, 0x0D, 0x0A};

    {
        auto out = u::OpenBinaryOutput(stream_path, &err);
        CHECK(out.has_value() && err.empty());
        if (out.has_value()) {
            out->write(reinterpret_cast<const char*>(payload.data()),
                       static_cast<std::streamsize>(payload.size()));
        }
    }
    const auto read_back = u::ReadFileBytes(stream_path, &err);
    CHECK(read_back.has_value() &&
          *read_back == std::vector<std::uint8_t>(payload.begin(), payload.end()));

    // Parent path blocked by an existing regular file must fail cleanly.
    err.clear();
    CHECK(!u::EnsureParentDir(stream_path / "child.bin", &err) && !err.empty());
    err.clear();
    CHECK(!u::OpenBinaryOutput(tmp.path, &err).has_value() && !err.empty());
}

}  // namespace

}  // namespace bof3::test

int main() {
    bof3::test::TestEndianRoundTrip();
    bof3::test::TestEndianBounds();
    bof3::test::TestBitsAlignAndClamp();
    bof3::test::TestBitsSignExtendAndXor();
    bof3::test::TestStringsCaseAndTrim();
    bof3::test::TestStringsSplitAndHex();
    bof3::test::TestCrc32();
    bof3::test::TestFsAtomicAndRead();
    bof3::test::TestFsParentDirAndBinaryOutput();
    return bof3::test::g_failures == 0 ? 0 : 1;
}
