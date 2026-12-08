#include "psx/disc_source.h"
#include "psx/override_disc.h"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <ios>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#define CHECK(expr) ::psx::test::Check((expr), #expr, __FILE__, __LINE__)

namespace psx::test
{
inline int g_failures = 0;

inline void Check(bool ok, const char* what, const char* file, int line)
{
    if (!ok)
    {
        std::fprintf(stderr, "%s:%d: FAILED: %s\n", file, line, what);
        ++g_failures;
    }
}

namespace
{
namespace fs = std::filesystem;

constexpr std::uint8_t kOriginalFill = 0x11U;
constexpr std::uint8_t kModFill = 0x99U;
constexpr std::uint8_t kNewFileFill = 0x42U;
constexpr std::size_t kDataOffset = 24U;
const std::string kCnf = "BOOT = cdrom:\\SLUS_004.22;1\n";

fs::path TempFolder(const char* name)
{
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const fs::path folder =
        fs::temp_directory_path() / (std::string(name) + "-" + std::to_string(stamp));
    fs::remove_all(folder);
    fs::create_directories(folder);
    return folder;
}

void WriteBytes(const fs::path& path, const std::vector<std::uint8_t>& bytes)
{
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char*>(bytes.data()),
              static_cast<std::streamsize>(bytes.size()));
}

std::vector<std::uint8_t> TextBytes(const std::string& text)
{
    return {text.begin(), text.end()};
}

fs::path BuildBaseTree(const fs::path& root)
{
    const fs::path disc_dir = root / "disc";
    WriteBytes(disc_dir / "SYSTEM.CNF", TextBytes(kCnf));
    WriteBytes(disc_dir / "SLUS_004.22", std::vector<std::uint8_t>(kSectorSize, kOriginalFill));
    WriteBytes(disc_dir / "BIN" / "ETC" / "GAME.EMI",
               std::vector<std::uint8_t>(kSectorSize + 128U, kOriginalFill));
    WriteBytes(disc_dir / "BIN" / "ETC" / "KEEP.EMI",
               std::vector<std::uint8_t>(kSectorSize, 0x33U));
    return disc_dir;
}

void TestZeroOverheadWhenEmptyOrMissing()
{
    const fs::path root = TempFolder("bof3-override-empty");
    const fs::path disc_dir = BuildBaseTree(root);

    auto base1 = OpenExtractedTree(disc_dir, "SLUS_004.22");
    const DiscSource* raw1 = base1.get();
    std::size_t count = 99U;
    auto wrapped1 = WrapWithMods(std::move(base1), root / "nonexistent_mods", &count);
    CHECK(wrapped1.get() == raw1);
    CHECK(count == 0U);
    CHECK(CountModFiles(root / "nonexistent_mods") == 0U);

    const fs::path empty_mods = root / "empty_mods";
    fs::create_directories(empty_mods / "BIN" / "ETC");
    auto base2 = OpenExtractedTree(disc_dir, "SLUS_004.22");
    const DiscSource* raw2 = base2.get();
    auto wrapped2 = WrapWithMods(std::move(base2), empty_mods, &count);
    CHECK(wrapped2.get() == raw2);
    CHECK(count == 0U);

    wrapped1.reset();
    wrapped2.reset();
    fs::remove_all(root);
}

void TestOverrideFallbackAndCaseInsensitiveMatch()
{
    const fs::path root = TempFolder("bof3-override-active");
    const fs::path disc_dir = BuildBaseTree(root);
    const fs::path mods_dir = root / "mods";
    const std::vector<std::uint8_t> mod_game(kSectorSize + 256U, kModFill);
    const std::vector<std::uint8_t> new_file(512U, kNewFileFill);
    WriteBytes(mods_dir / "bin" / "etc" / "game.emi", mod_game);
    WriteBytes(mods_dir / "BIN" / "CUSTOM.DAT", new_file);

    auto base = OpenExtractedTree(disc_dir, "SLUS_004.22");
    const auto base_game = base->Find("BIN/ETC/GAME.EMI");
    CHECK(base_game.has_value());

    const DiscSource* raw_base = base.get();
    std::size_t count = 0U;
    auto wrapped = WrapWithMods(std::move(base), mods_dir, &count);
    CHECK(wrapped != nullptr);
    CHECK(wrapped.get() != raw_base);
    CHECK(count == 2U);
    CHECK(CountModFiles(mods_dir) == 2U);

    // Loose override replaces file with case-insensitive PS1 path matching (\ and ;1).
    CHECK(wrapped->ReadFile("BIN/ETC/GAME.EMI") == mod_game);
    CHECK(wrapped->ReadFile("\\bin\\etc\\game.emi;1") == mod_game);
    CHECK(wrapped->ReadFile("bin/custom.dat;1") == new_file);

    // Unmodified files transparently fall back to base disc.
    const auto keep = wrapped->ReadFile("BIN/ETC/KEEP.EMI");
    CHECK(keep.has_value() && keep->size() == kSectorSize && (*keep)[0] == 0x33U);
    CHECK(wrapped->ReadFile("SYSTEM.CNF") == TextBytes(kCnf));

    // Direct LBA read on the overridden base LBA also serves the override sector.
    if (base_game.has_value())
    {
        std::array<std::uint8_t, kRawSectorSize> raw{};
        CHECK(wrapped->ReadSector(base_game->lba, raw.data()));
        CHECK(raw[kDataOffset] == kModFill);
    }

    CHECK(wrapped->Describe().find("2 overrides") != std::string::npos);
    wrapped.reset();
    fs::remove_all(root);
}

void TestOverridePostDiscLbaAndLargeFile()
{
    const fs::path root = TempFolder("bof3-override-large");
    const fs::path disc_dir = BuildBaseTree(root);
    const fs::path mods_dir = root / "mods";
    const std::vector<std::uint8_t> big_keep((kSectorSize * 3U) + 64U, 0x77U);
    WriteBytes(mods_dir / "BIN" / "ETC" / "KEEP.EMI", big_keep);
    WriteBytes(mods_dir / "BIN" / "CUSTOM.DAT", std::vector<std::uint8_t>(512U, kNewFileFill));

    auto base = OpenExtractedTree(disc_dir, "SLUS_004.22");
    const auto base_keep = base->Find("BIN/ETC/KEEP.EMI");
    CHECK(base_keep.has_value());
    auto wrapped = WrapWithMods(std::move(base), mods_dir);
    // Synthetic override LBAs must be contiguous post-disc LBAs (valid 8-bit BCD MSF, < 445500).
    const auto custom = wrapped->Find("BIN/CUSTOM.DAT");
    CHECK(custom.has_value() && custom->lba < 445500U);
    // Larger-than-base override is NOT clamped to base_sectors when read via base LBA.
    if (base_keep.has_value())
    {
        std::array<std::uint8_t, kRawSectorSize> raw{};
        CHECK(wrapped->ReadSector(base_keep->lba + 2U, raw.data()));
        CHECK(raw[kDataOffset] == 0x77U);
    }
    wrapped.reset();
    fs::remove_all(root);
}

} // namespace
} // namespace psx::test

int main()
{
    psx::test::TestZeroOverheadWhenEmptyOrMissing();
    psx::test::TestOverrideFallbackAndCaseInsensitiveMatch();
    psx::test::TestOverridePostDiscLbaAndLargeFile();
    return psx::test::g_failures == 0 ? 0 : 1;
}
