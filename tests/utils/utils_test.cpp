#include "utils/bits.h"
#include "utils/crc32.h"
#include "utils/endian.h"
#include "utils/fs.h"
#include "utils/platform.h"
#include "utils/strings.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <span>
#include <string>
#include <system_error>
#include <vector>

#define CHECK(...) ::bof3::test::Check((__VA_ARGS__), #__VA_ARGS__, __FILE__, __LINE__)

namespace bof3::test {
namespace {
namespace fs = std::filesystem;
namespace u = bof3::utils;
int g_failures = 0;

void Check(bool ok, const char* what, const char* file, int line) {
    if (!ok) {
        std::fprintf(stderr, "%s:%d: FAILED: %s\n", file, line, what);
        ++g_failures;
    }
}

struct ALIGN_N(16) AlignedProbe {
    std::uint8_t value = 0;
};

BOF3_API FORCEINLINE constexpr int ForceInlineAdd(int x) {
    return x >= 0 ? x + 1 : (BOF3_UNREACHABLE(), 0);
}

static_assert((PLATFORM_WINDOWS + PLATFORM_LINUX + PLATFORM_MACOS) == 1);
static_assert((ARCH_X86 + ARCH_X64 + ARCH_ARM64) == 1);
static_assert((COMPILER_GCC + COMPILER_CLANG + COMPILER_MSVC) == 1);
static_assert(alignof(AlignedProbe) == 16 && ForceInlineAdd(41) == 42);

constexpr std::array<std::uint8_t, 8> kSample = {0x01, 0x23, 0x45, 0x67, 0x89, 0xAB, 0xCD, 0xEF};
static_assert(u::ReadLe16(kSample.data()) == 0x2301U && u::ReadBe16(kSample.data()) == 0x0123U &&
              u::ReadLe32(kSample.data()) == 0x67452301U &&
              u::ReadBe32(kSample.data()) == 0x01234567U &&
              u::ReadLe64(kSample.data()) == 0xEFCDAB8967452301ULL &&
              u::ReadBe64(kSample.data()) == 0x0123456789ABCDEFULL);
static_assert([] {
    std::array<std::uint8_t, 8> b{};
    return u::TryWriteLe16(b, 0, 0xCAFEU) && u::TryReadLe16(b, 0) == 0xCAFEU &&
           u::TryWriteBe32(b, 2, 0x12345678U) && u::TryReadBe32(b, 2) == 0x12345678U &&
           u::TryWriteLe64(b, 0, 0x0123456789ABCDEFULL) && !u::TryWriteLe32(b, 5, 0U) &&
           !u::TryReadBe64(b, 1).has_value();
}());
static_assert(u::IsPowerOfTwo(16U) && !u::IsPowerOfTwo(0U) && !u::IsPowerOfTwo(6U) &&
              u::AlignUp(13U, 4U) == 16U && u::AlignDown(13U, 4U) == 12U &&
              u::AlignUp(2353U, 2352U) == 4704U && u::AlignUp(100U, 0U) == 100U &&
              u::Clamp16(40000) == 32767 && u::Clamp16(-40000) == -32768 &&
              u::SignExtend<4>(0xFU) == -1 && u::SignExtend<12>(0x800U) == -2048 &&
              u::XorChecksum(kSample) ==
                  (0x01U ^ 0x23U ^ 0x45U ^ 0x67U ^ 0x89U ^ 0xABU ^ 0xCDU ^ 0xEFU));

NOINLINE void TestStringsCrc32AndFs() {
    CHECK(u::TrimAscii(" \t hi \r\n") == "hi" && u::TrimAscii(" \t ").empty());
    CHECK(u::LowerAscii("AbC-1_z!") == "abc-1_z!" && u::UpperAscii("AbC-1_z!") == "ABC-1_Z!");
    CHECK(u::EqualsIgnoreCaseAscii("SLUS_004.22", "slus_004.22") &&
          !u::EqualsIgnoreCaseAscii("abc", "abd") &&
          u::StartsWithIgnoreCaseAscii("BOOT = cdrom:", "boot =") &&
          !u::StartsWithIgnoreCaseAscii("ab", "abc"));
    const auto split = u::SplitTrimmed(" , alpha , , beta , ", ',');
    CHECK(split.size() == 2 && split[0] == "alpha" && split[1] == "beta" &&
          u::SplitTrimmed("A ++ B", '+', false).size() == 3);
    const std::array<std::uint8_t, 4> hex = {0x00, 0x0A, 0xDE, 0xAF};
    CHECK(u::HexEncode(hex) == "000adeaf" && u::HexEncode(hex, true) == "000ADEAF");

    const std::array<std::uint8_t, 9> vec = {'1', '2', '3', '4', '5', '6', '7', '8', '9'};
    const std::uint32_t part = u::Crc32Update(0U, std::span<const std::uint8_t>(vec).first(4));
    CHECK(u::Crc32({}) == 0U && u::Crc32(vec) == 0xCBF43926U &&
          u::Crc32Update(part, std::span<const std::uint8_t>(vec).subspan(4)) == 0xCBF43926U);

    std::error_code ec;
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const fs::path dir = fs::temp_directory_path(ec) / ("bof3-utils-test-" + std::to_string(stamp));
    fs::remove_all(dir, ec);
    std::string err;
    const fs::path file = dir / "a" / "b" / "data.bin";
    const std::vector<std::uint8_t> v1 = {0x00, 0x01, 0xFF};
    const std::vector<std::uint8_t> v2 = {0x42, 0x43};
    CHECK(u::WriteFileAtomic(file, v1, &err) && err.empty() && u::ReadFileBytes(file) == v1 &&
          !fs::exists(fs::path(file.string() + ".tmp"), ec));
    CHECK(u::WriteFileAtomic(file, v2, &err) && u::ReadFileBytes(file) == v2 &&
          !u::ReadFileBytes(dir / "missing.bin", &err).has_value() && !err.empty());
    const fs::path out_path = dir / "out" / "audio.bin";
    if (auto out = u::OpenBinaryOutput(out_path, &err); out.has_value()) {
        out->write("RIFF", 4);
    }
    CHECK(u::ReadFileBytes(out_path) == std::vector<std::uint8_t>{'R', 'I', 'F', 'F'} &&
          !u::OpenBinaryOutput(dir, &err).has_value() && !err.empty());
    fs::remove_all(dir, ec);
}
}  // namespace
}  // namespace bof3::test

int main() {
    bof3::test::TestStringsCrc32AndFs();
    return bof3::test::g_failures == 0 ? 0 : 1;
}
