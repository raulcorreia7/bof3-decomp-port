#include "core/arena.h"
#include "core/bits.h"
#include "core/endian.h"
#include "core/fs.h"
#include "core/hash.h"
#include "core/log.h"
#include "core/math.h"
#include "core/memory.h"
#include "core/raii.h"
#include "core/strings.h"
#include "platform/platform.h"

#include <array>
#include <chrono>
#include <climits>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <span>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#define CHECK(...) ::core::test::Check((__VA_ARGS__), #__VA_ARGS__, __FILE__, __LINE__)

namespace core::test
{
namespace
{
namespace fs = std::filesystem;
namespace u = core;
int g_failures = 0;

void Check(bool ok, const char* what, const char* file, int line)
{
    if (!ok)
    {
        std::fprintf(stderr, "%s:%d: FAILED: %s\n", file, line, what);
        ++g_failures;
    }
}

struct CORE_ALIGN_N(16) AlignedProbe
{
    std::uint8_t value = 0;
};

CORE_API CORE_FORCEINLINE constexpr int ForceInlineAdd(int x)
{
    return x >= 0 ? x + 1 : (CORE_UNREACHABLE(), 0);
}

static_assert((CORE_PLATFORM_WINDOWS + CORE_PLATFORM_LINUX + CORE_PLATFORM_MACOS) == 1);
static_assert((CORE_ARCH_X86 + CORE_ARCH_X64 + CORE_ARCH_ARM64) == 1);
static_assert((CORE_COMPILER_GCC + CORE_COMPILER_CLANG + CORE_COMPILER_MSVC) == 1);
static_assert(alignof(AlignedProbe) == 16 && ForceInlineAdd(41) == 42);

constexpr std::array<std::uint8_t, 8> kSample = {0x01, 0x23, 0x45, 0x67, 0x89, 0xAB, 0xCD, 0xEF};
static_assert(u::ReadLe16(kSample.data()) == 0x2301U && u::ReadBe16(kSample.data()) == 0x0123U &&
              u::ReadLe32(kSample.data()) == 0x67452301U &&
              u::ReadBe32(kSample.data()) == 0x01234567U &&
              u::ReadLe64(kSample.data()) == 0xEFCDAB8967452301ULL);
static_assert(
    []
    {
        std::array<std::uint8_t, 8> b{};
        u::WriteLe16(b.data(), 0xCAFEU);
        u::WriteLe32(b.data() + 2, 0x12345678U);
        return u::ReadLe16(b.data()) == 0xCAFEU && u::TryReadLe32(b, 2) == 0x12345678U &&
               !u::TryReadLe32(b, 5).has_value();
    }());
static_assert(u::Clamp(-5, 1, 10) == 1 && u::Clamp(4, 1, 10) == 4 && u::Clamp(99, 1, 10) == 10 &&
              u::Clamp(7, 7, 7) == 7 && u::Clamp<std::uint64_t>(5U, 10U, 20U) == 10U &&
              u::Clamp(2.5F, 0.0F, 1.0F) == 1.0F && u::Clamp(-0.5F, 0.0F, 1.0F) == 0.0F &&
              u::Clamp(0.25F, 0.0F, 1.0F) == 0.25F && u::Clamp16(70000) == 32767 &&
              u::Clamp16(-70000) == -32768 && u::Clamp16(-3) == -3);
static_assert(u::CeilDiv(0, 100) == 0 && u::CeilDiv(1, 100) == 1 && u::CeilDiv(100, 100) == 1 &&
              u::CeilDiv(101, 100) == 2 && u::CeilDiv(-1, 10) == 0 && u::CeilDiv(-11, 10) == -1 &&
              u::CeilDiv<std::uint32_t>(7U, 2U) == 4U);
static_assert(u::DivRoundNearest(255, 31) == 8 && u::DivRoundNearest(31 * 255, 31) == 255 &&
              u::DivRoundNearest(127, 255) == 0 && u::DivRoundNearest(128, 255) == 1 &&
              u::DivRoundNearest(100, 100) == 1);
static_assert(u::MoveTowards(0.0F, 1.0F, 0.25F) == 0.25F &&
              u::MoveTowards(1.0F, 0.0F, 0.25F) == 0.75F &&
              u::MoveTowards(0.9F, 1.0F, 0.25F) == 1.0F && u::MoveTowards(3, 3, 10) == 3);
static_assert(u::PosMod(-1, 12) == 11 && u::PosMod(13, 12) == 1 && u::PosMod(-12, 12) == 0 &&
              u::PosMod(5, 12) == 5);
static_assert(u::SignExtend<11>(0x7FFU) == -1 && u::SignExtend<11>(0x400U) == -1024 &&
              u::SignExtend<11>(0x3FFU) == 1023 && u::SignExtend<11>(0xFFFFU) == -1);
static_assert(u::AlignUp(13U, 4U) == 16U && u::AlignDown(13U, 4U) == 12U &&
              u::AlignUp(2353U, 2352U) == 4704U && u::AlignUp(100U, 0U) == 100U &&
              u::SignExtend<4>(0xFU) == -1 && u::SignExtend<12>(0x800U) == -2048 &&
              u::XorChecksum(kSample) ==
                  (0x01U ^ 0x23U ^ 0x45U ^ 0x67U ^ 0x89U ^ 0xABU ^ 0xCDU ^ 0xEFU));

CORE_NOINLINE void TestStringsAndFs()
{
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
    CHECK(u::EnsureParentDir(out_path, &err));
    if (u::UniqueFile out = u::OpenFile(out_path, "wb"))
    {
        (void)std::fwrite("RIFF", 1U, 4U, out.get());
    }
    CHECK(u::ReadFileBytes(out_path) == std::vector<std::uint8_t>{'R', 'I', 'F', 'F'} &&
          !u::OpenFile(dir, "wb"));
    fs::remove_all(dir, ec);
}

struct DummyOwner
{
    int release_count = 0;
    int last_id = 0;
};

struct DummyResource
{
    int id = 0;
};

void ReleaseDummyResource(DummyOwner* owner, DummyResource* res)
{
    ++owner->release_count;
    owner->last_id = res->id;
}

using DummyBound = core::BoundHandle<DummyOwner, DummyResource, ReleaseDummyResource>;

void TestRaii()
{
    int exit_hits = 0;
    {
        auto guard = core::MakeScopeExit([&]() { ++exit_hits; });
        auto moved = std::move(guard);
    }
    CHECK(exit_hits == 1);
    {
        auto released = core::MakeScopeExit([&]() { ++exit_hits; });
        released.Release();
    }
    CHECK(exit_hits == 1);

    DummyOwner owner{};
    DummyResource r1{.id = 7};
    DummyResource r2{.id = 9};
    {
        DummyBound h(&owner, &r1);
        CHECK(static_cast<bool>(h) && h.Get() == &r1 && h.OwnerPtr() == &owner);
        DummyBound h2 = std::move(h);
        CHECK(owner.release_count == 0 && h2.Get() == &r1);
        h2.Reset(&owner, &r2);
        CHECK(owner.release_count == 1 && owner.last_id == 7);
    }
    CHECK(owner.release_count == 2 && owner.last_id == 9);

    core::UniqueMalloc<int> mem(static_cast<int*>(std::malloc(sizeof(int))));
    CHECK(mem != nullptr);
}

void TestAsyncLog()
{
    std::error_code ec;
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const fs::path log_file =
        fs::temp_directory_path(ec) / ("bof3-log-test-" + std::to_string(stamp) + ".log");
    u::Log::SetStderr(false);
    u::Log::SetLevel(u::LogLevel::Debug);
    CHECK(u::Log::Open(log_file) && u::Log::Path() == log_file);
    constexpr int kThreads = 4;
    constexpr int kPerThread = 64;
    std::vector<std::thread> workers;
    workers.reserve(kThreads);
    for (int t = 0; t < kThreads; ++t)
    {
        workers.emplace_back(
            [t]()
            {
                for (int i = 0; i < kPerThread; ++i)
                {
                    u::Log::Info("mt", "worker={} item={}", t, i);
                }
            });
    }
    for (std::thread& w : workers)
    {
        w.join();
    }
    u::Log::Flush();
    std::array<char, 256> tail{};
    CHECK(u::Log::CopyTailUnsafe(tail) > 0U);
    u::Log::Close();
    const auto bytes = u::ReadFileBytes(log_file);
    CHECK(bytes.has_value() && !bytes->empty());
    fs::remove(log_file, ec);
    u::Log::SetStderr(true);
}

void TestLogChannelsAndLazyMacros()
{
    u::Log::SetStderr(false);
    u::Log::ClearChannelLevels();
    u::Log::SetLevel(u::LogLevel::Warn);
    CHECK(u::Log::ApplyChannelSpec("cd=debug,spu=off"));
    CHECK(u::Log::ShouldLog(u::LogLevel::Debug, "cd"));
    CHECK(!u::Log::ShouldLog(u::LogLevel::Error, "spu"));
    CHECK(!u::Log::ShouldLog(u::LogLevel::Info, "other"));

    int evals = 0;
    constexpr int kProbeValue = 42;
    auto probe = [&]()
    {
        ++evals;
        return kProbeValue;
    };
    BOF3_LOG_INFO("other", "skip {}", probe());
    BOF3_LOG_ERROR("spu", "skip {}", probe());
    CHECK(evals == 0);
    BOF3_LOG_DEBUG("cd", "emit {}", probe());
    CHECK(evals == 1);
    u::Log::ClearChannelLevels();
    u::Log::SetStderr(true);
}

void TestLogRingAndRotation()
{
    std::error_code ec;
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const fs::path log_file =
        fs::temp_directory_path(ec) / ("bof3-log-rot-" + std::to_string(stamp) + ".log");
    fs::path prev_file = log_file;
    prev_file.replace_extension(".previous.log");

    u::Log::SetStderr(false);
    std::vector<u::LogEntry> latest;
    const std::uint64_t seq_before = u::Log::ReadRing(0U, latest, 1U);
    constexpr std::size_t kCapBytes = 120U;
    constexpr int kRotLines = 6;
    u::Log::SetMaxFileBytes(kCapBytes);
    CHECK(u::Log::Open(log_file));
    for (int i = 0; i < kRotLines; ++i)
    {
        u::Log::Error("cd", "rotation-entry-{:02}-payload-padding", i);
    }
    u::Log::Flush();
    u::Log::Close();
    u::Log::SetMaxFileBytes(u::Log::kDefaultMaxFileBytes);

    std::vector<u::LogEntry> ring;
    u::Log::ReadRing(seq_before, ring);
    CHECK(ring.size() >= static_cast<std::size_t>(kRotLines));
    CHECK(fs::exists(prev_file, ec));
    fs::remove(log_file, ec);
    fs::remove(prev_file, ec);
    u::Log::SetStderr(true);
}

void TestArenaAndMappedFile()
{
    u::StackArena<256> stack_arena;
    u::Arena& arena = stack_arena.Get();
    CHECK(arena.Capacity() == 256U);
    CHECK(arena.Used() == 0U);

    auto* a = arena.Alloc<std::uint32_t>(4U);
    CHECK(a != nullptr);
    CHECK(reinterpret_cast<std::uintptr_t>(a) % alignof(std::uint32_t) == 0U);
    const std::size_t mark = arena.Mark();
    {
        u::ArenaScope scope(arena);
        const std::string_view dup = arena.DupString("bof3-arena");
        CHECK(dup == "bof3-arena");
        CHECK(arena.Used() > mark);
    }
    CHECK(arena.Used() == mark);
    CHECK(arena.AllocBytes(512U) == nullptr);
    arena.Reset();
    CHECK(arena.Used() == 0U);

    u::HeapArena heap_arena(128U);
    auto span = heap_arena.Get().AllocSpan<std::uint64_t>(8U);
    CHECK(span.size() == 8U);

    const fs::path map_file = fs::temp_directory_path() / "bof3_mapped_file_test.bin";
    const std::array<std::uint8_t, 5> payload = {1U, 2U, 3U, 4U, 5U};
    CHECK(u::WriteFileAtomic(map_file, payload));
    {
        const u::MappedFile mapped = u::MappedFile::Open(map_file, true);
        CHECK(mapped.IsOpen());
        CHECK(mapped.Size() == payload.size());
        CHECK(mapped.Bytes().size() == payload.size());
        CHECK(mapped.Data()[0] == 1U && mapped.Data()[4] == 5U);
    }
    std::error_code ec;
    fs::remove(map_file, ec);
}

void TestSharedScratchLease()
{
    CHECK(u::SharedScratchUserCount() == 0U);
    CHECK(u::SharedScratchCapacity() == 0U);
    {
        u::ScratchLease lease_a;
        lease_a.Acquire();
        CHECK(u::SharedScratchUserCount() == 1U);
        CHECK(u::SharedScratchCapacity() == u::kSharedScratchArenaBytes);
        {
            u::ScratchLease lease_b;
            lease_b.Acquire();
            CHECK(u::SharedScratchUserCount() == 2U);
            CHECK(!u::SharedScratchArena().AllocSpan<std::uint8_t>(64U).empty());
        }
        CHECK(u::SharedScratchUserCount() == 1U);
        CHECK(u::SharedScratchCapacity() == u::kSharedScratchArenaBytes);
    }
    CHECK(u::SharedScratchUserCount() == 0U);
    CHECK(u::SharedScratchCapacity() == 0U);
}

void TestFastHash()
{
    const std::uint64_t empty = u::FastHash64({});
    CHECK(empty == u::FastHash64({}));
    CHECK(empty != u::FastHash64({}, 1ULL));
    std::vector<std::uint8_t> buf(256U);
    for (std::size_t i = 0U; i < buf.size(); ++i)
    {
        buf[i] = static_cast<std::uint8_t>((i * 37U) + 11U);
    }
    for (const std::size_t len :
         {std::size_t{1U}, std::size_t{3U}, std::size_t{4U}, std::size_t{8U}, std::size_t{16U},
          std::size_t{17U}, std::size_t{48U}, std::size_t{49U}, std::size_t{256U}})
    {
        const std::span<const std::uint8_t> slice(buf.data(), len);
        const std::uint64_t h0 = u::FastHash64(slice);
        CHECK(h0 == u::FastHash64(slice));
        buf[len - 1U] ^= 1U;
        CHECK(u::FastHash64(slice) != h0);
        buf[len - 1U] ^= 1U;
    }
}

void CheckAbs()
{
    CHECK(u::AbsInt(0) == 0);
    CHECK(u::AbsInt(5) == 5);
    CHECK(u::AbsInt(-5) == 5);
    CHECK(u::AbsInt(INT_MAX) == INT_MAX);
    CHECK(u::AbsInt(INT_MIN) == INT_MIN);
}

void CheckMemory()
{
    std::array<char, 8> dst{};
    CHECK(u::MemoryCopy(dst.data(), "abc", 3) == dst.data());
    CHECK(std::memcmp(dst.data(), "abc", 3) == 0);
    CHECK(u::MemoryCopy(dst.data(), nullptr, 0) == dst.data());
    CHECK(u::MemoryCopy(nullptr, "abc", 3) == nullptr);
    std::array<char, 6> overlap{'a', 'b', 'c', 'd', 'e', 'f'};
    CHECK(u::MemoryCopy(overlap.data() + 1, overlap.data(), 4) == overlap.data() + 1);
    CHECK(std::memcmp(overlap.data(), "aabcd", 5) == 0);
    CHECK(u::MemoryMove(overlap.data(), overlap.data() + 1, 3) == overlap.data());
    CHECK(u::MemorySet(dst.data(), 'x', 3) == dst.data());
    CHECK(std::memcmp(dst.data(), "xxx", 3) == 0);
    CHECK(u::MemorySet(nullptr, 'x', 3) == nullptr);
    CHECK(u::MemorySet(dst.data(), 'y', 0) == dst.data());
}

void CheckStrings()
{
    CHECK(u::StringLength("abcd") == 4);
    CHECK(u::StringLength(nullptr) == 0);
    std::array<char, 8> buf{};
    buf.fill('z');
    CHECK(u::StringCopy(buf.data(), "hi") == buf.data());
    CHECK(std::strcmp(buf.data(), "hi") == 0);
    buf.fill('z');
    CHECK(u::StringCopyN(buf.data(), "hi", 5) == buf.data());
    CHECK(buf[0] == 'h' && buf[1] == 'i' && buf[2] == '\0' && buf[3] == '\0' && buf[4] == '\0');
    CHECK(u::StringAppend(buf.data(), "!") == buf.data());
    CHECK(std::strcmp(buf.data(), "hi!") == 0);
    CHECK(u::StringCompare("a", "a") == 0);
    CHECK(u::StringCompare("a", "b") < 0);
    CHECK(u::StringCompare(nullptr, "") == 0);
    CHECK(u::StringCompare("", nullptr) == 0);
    CHECK(u::StringCompare("a", nullptr) > 0);
    CHECK(u::StringCompareN("abc", "abd", 2) == 0);
    CHECK(u::StringCompareN("abc", "abd", 3) < 0);
    CHECK(u::StringCompareN(nullptr, "abc", 0) == 0);
}

void CheckSprintf()
{
    std::array<char, 256> out{};
    CHECK(CoreWriteFormatted(out.data(), "%3d", 7) == 3);
    CHECK(std::strcmp(out.data(), "  7") == 0);
    CHECK(CoreWriteFormatted(out.data(), "%02d", 5) == 2);
    CHECK(std::strcmp(out.data(), "05") == 0);
    CHECK(CoreWriteFormatted(out.data(), "%d", -42) == 3);
    CHECK(std::strcmp(out.data(), "-42") == 0);
    CHECK(CoreWriteFormatted(out.data(), "%05d", -42) == 5);
    CHECK(std::strcmp(out.data(), "-0042") == 0);
    CHECK(CoreWriteFormatted(out.data(), "%d", INT_MIN) == 11);
    CHECK(std::strcmp(out.data(), "-2147483648") == 0);
    CHECK(CoreWriteFormatted(out.data(), "%02X", 0xAB) == 2);
    CHECK(std::strcmp(out.data(), "AB") == 0);
    CHECK(CoreWriteFormatted(out.data(), "%u", 4000000000U) == 10);
    CHECK(std::strcmp(out.data(), "4000000000") == 0);
    CHECK(CoreWriteFormatted(out.data(), "%-5d|", 7) == 6);
    CHECK(std::strcmp(out.data(), "7    |") == 0);
    CHECK(CoreWriteFormatted(out.data(), "%s-%c-%%", "hi", 'x') == 6);
    CHECK(std::strcmp(out.data(), "hi-x-%") == 0);
    std::array<char, 64> expected{};
    std::snprintf(expected.data(), expected.size(), "%f", 1.5);
    CHECK(CoreWriteFormatted(out.data(), "%f", 1.5) ==
          static_cast<int>(std::strlen(expected.data())));
    CHECK(std::strcmp(out.data(), expected.data()) == 0);
    const std::string long_text(300, 'a');
    CHECK(CoreWriteFormatted(out.data(), "%s", long_text.c_str()) == 128);
    CHECK(std::strlen(out.data()) == 128);
    CHECK(CoreWriteFormatted(nullptr, "%d", 1) == -1);
    CHECK(CoreWriteFormatted(out.data(), nullptr) == -1);
    CHECK(out[0] == '\0');
}

void TestMemory()
{
    CheckAbs();
    CheckMemory();
    CheckStrings();
    CheckSprintf();
}

}
}

int main()
{
    core::test::TestStringsAndFs();
    core::test::TestRaii();
    core::test::TestAsyncLog();
    core::test::TestLogChannelsAndLazyMacros();
    core::test::TestLogRingAndRotation();
    core::test::TestArenaAndMappedFile();
    core::test::TestSharedScratchLease();
    core::test::TestFastHash();
    core::test::TestMemory();
    return core::test::g_failures == 0 ? 0 : 1;
}
