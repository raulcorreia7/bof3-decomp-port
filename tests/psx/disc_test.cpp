#include "psx/disc.h"

#include "../test_util.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <ios>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#define CHECK(expr) ::psx::test::Check((expr), #expr, __FILE__, __LINE__)

namespace psx::test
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

namespace fs = std::filesystem;

constexpr std::uint32_t kCnfLba = 20;
constexpr std::uint32_t kExeLba = 21;
constexpr std::uint32_t kStreamLba = 30;
constexpr std::uint32_t kVolumeDescriptorLba = 16;
constexpr std::uint32_t kRootLba = 18;
constexpr std::size_t kRootRecordOffset = 156;
constexpr std::uint8_t kStreamFill = 0x5A;
const std::string kCnf = "BOOT = cdrom:\\SLUS_004.22;1\n";

fs::path TempFolder(const char* name)
{
    const fs::path folder = test_util::MakeTempDir(name);
    fs::create_directories(folder / "BIN");
    return folder;
}

void WriteFile(const fs::path& path, const std::vector<std::uint8_t>& bytes)
{
    std::ofstream(path, std::ios::binary)
        .write(reinterpret_cast<const char*>(bytes.data()),
               static_cast<std::streamsize>(bytes.size()));
}

std::vector<std::uint8_t> ExeBytes()
{
    std::vector<std::uint8_t> data(kSectorSize + 100);
    for (std::size_t i = 0; i < data.size(); ++i)
    {
        data[i] = static_cast<std::uint8_t>(i);
    }
    return data;
}

std::vector<std::uint8_t> Bytes(const std::string& text)
{
    return {text.begin(), text.end()};
}

void WriteTree(const fs::path& root, bool upper)
{
    const std::vector<std::uint8_t> stream(std::size_t{2U} * kXaSectorSize, kStreamFill);
    WriteFile(root / (upper ? "SYSTEM.CNF" : "system.cnf;1"), Bytes(kCnf));
    WriteFile(root / (upper ? "SLUS_004.22" : "slus_004.22;1"), ExeBytes());
    WriteFile(root / "BIN" / (upper ? "A.STR" : "a.str;1"), stream);
}

void CheckTree(bool upper)
{
    const fs::path root = TempFolder(upper ? "bof3-tree-upper" : "bof3-tree-lower");
    WriteTree(root, upper);
    const std::array candidates = {root / "missing", root};
    auto disc = LocateDisc(candidates, "SLUS_004.22");
    CHECK(disc != nullptr);
    if (!disc)
    {
        fs::remove_all(root);
        return;
    }

    CHECK(disc->ReadFile("SLUS_004.22") == ExeBytes());
    const std::array<std::uint32_t, 3> slot_lbas = {kStreamLba, kCnfLba, kExeLba};
    disc->BindSlotLbas(slot_lbas);

    const auto exe = disc->Find("\\slus_004.22;1");
    CHECK(exe && exe->lba == kExeLba && exe->size == ExeBytes().size());
    CHECK(disc->ReadFile("SLUS_004.22") == ExeBytes());
    const auto stream = disc->Find("BIN/A.STR");
    CHECK(stream && stream->lba == kStreamLba && stream->size == 2 * kSectorSize);

    std::array<std::uint8_t, kRawSectorSize> raw{};
    CHECK(disc->ReadSector(kStreamLba + 1, raw.data()));
    CHECK(raw[15] == 2 && raw[16] == kStreamFill && raw[16 + kXaSectorSize - 1] == kStreamFill);
    CHECK(raw[12] == 0x00 && raw[13] == 0x02 && raw[14] == 0x31);
    CHECK(!disc->ReadSector(kStreamLba - 5, raw.data()));
    disc.reset();
    fs::remove_all(root);
}

std::vector<std::uint8_t> Record(const std::string& name, std::uint32_t lba, std::uint32_t size)
{
    constexpr std::size_t kNameOffset = 33;
    std::vector<std::uint8_t> record(kNameOffset + name.size() + (name.size() % 2 == 0 ? 1 : 0));
    record[0] = static_cast<std::uint8_t>(record.size());
    std::memcpy(&record[2], &lba, sizeof(lba));
    std::memcpy(&record[10], &size, sizeof(size));
    record[32] = static_cast<std::uint8_t>(name.size());
    std::memcpy(&record[kNameOffset], name.data(), name.size());
    return record;
}

std::vector<std::uint8_t> IsoTrack()
{
    const std::uint32_t sectors = kCnfLba + 1;
    std::vector<std::uint8_t> track(static_cast<std::size_t>(sectors) * kRawSectorSize);
    std::vector<std::vector<std::uint8_t>> payloads(sectors,
                                                    std::vector<std::uint8_t>(kSectorSize));

    const auto root = Record(std::string(1, '\0'), kRootLba, kSectorSize);
    std::memcpy(&payloads[kVolumeDescriptorLba][kRootRecordOffset], root.data(), root.size());
    const auto cnf = Record("SYSTEM.CNF;1", kCnfLba, static_cast<std::uint32_t>(kCnf.size()));
    std::memcpy(payloads[kRootLba].data(), cnf.data(), cnf.size());
    std::memcpy(payloads[kCnfLba].data(), kCnf.data(), kCnf.size());

    for (std::uint32_t lba = 0; lba < sectors; ++lba)
    {
        ComposeSector(lba, payloads[lba], &track[static_cast<std::size_t>(lba) * kRawSectorSize]);
    }
    return track;
}

void CheckCueImage()
{
    const fs::path folder = TempFolder("bof3-cue");
    WriteFile(folder / "game.bin", IsoTrack());
    std::ofstream(folder / "game.cue") << "FILE \"game.bin\" BINARY\n  TRACK 01 MODE2/2352\n";

    const std::array candidates = {folder};
    auto disc = LocateDisc(candidates, "SLUS_004.22");
    CHECK(disc != nullptr && disc->Cue() == folder / "game.cue");
    if (!disc)
    {
        fs::remove_all(folder);
        return;
    }
    CHECK(disc->ReadFile("system.cnf") == Bytes(kCnf));
    CHECK(!disc->Find("BIN/A.STR"));

    std::array<std::uint8_t, kRawSectorSize> raw{};
    std::array<std::uint8_t, kRawSectorSize> scratch{};
    for (std::uint32_t lba = 0U; lba < disc->TotalSectors(); ++lba)
    {
        CHECK(disc->ReadSector(lba, raw.data()));
        const std::span<const std::uint8_t> view = disc->SectorView(lba, scratch);
        CHECK(view.size() == kRawSectorSize);
        CHECK(view.data() != scratch.data());
        CHECK(std::equal(view.begin(), view.end(), raw.begin()));
    }

    disc.reset();
    fs::remove_all(folder);
}

void CheckBindSlotLbasBounds()
{
    const fs::path root = TempFolder("bof3-slot-bounds");
    WriteTree(root, true);
    const std::vector<std::uint8_t> extra(kSectorSize, 0x33);
    WriteFile(root / "BIN" / "B.STR", extra);
    WriteFile(root / "BIN" / "C.STR", extra);
    auto disc = OpenExtractedTree(root, "SLUS_004.22");

    // Fewer than 2 slots: must not underflow or drop existing entries.
    const std::array<std::uint32_t, 1> short_slots = {99};
    disc->BindSlotLbas(short_slots);
    CHECK(disc->ReadFile("SYSTEM.CNF") == Bytes(kCnf));

    // More subfiles (3) than subfile slots (3 - 2 = 1): must clamp and not clobber root LBAs.
    const std::array<std::uint32_t, 3> slot_lbas = {kStreamLba, kCnfLba, kExeLba};
    disc->BindSlotLbas(slot_lbas);
    const auto a = disc->Find("BIN/A.STR");
    const auto cnf = disc->Find("SYSTEM.CNF");
    const auto exe = disc->Find("SLUS_004.22");
    CHECK(a && a->lba == kStreamLba);
    CHECK(cnf && cnf->lba == kCnfLba);
    CHECK(exe && exe->lba == kExeLba);
    CHECK(!disc->Find("BIN/B.STR"));
    CHECK(!disc->Find("BIN/C.STR"));
    CHECK(disc->ReadFile("SYSTEM.CNF") == Bytes(kCnf));
    CHECK(disc->ReadFile("SLUS_004.22") == ExeBytes());
    disc.reset();
    fs::remove_all(root);
}

void CheckCustomBootExe()
{
    const fs::path root = TempFolder("bof3-tree-custom-exe");
    const std::string cnf = "BOOT = cdrom:\\SLPS_009.90;1\n";
    const std::vector<std::uint8_t> stream(std::size_t{2U} * kXaSectorSize, kStreamFill);
    WriteFile(root / "SYSTEM.CNF", Bytes(cnf));
    WriteFile(root / "SLPS_009.90", ExeBytes());
    WriteFile(root / "BIN" / "A.STR", stream);

    CHECK(HoldsExtractedDisc(root, "SLPS_009.90"));
    CHECK(!HoldsExtractedDisc(root, "SLUS_004.22"));
    CHECK(!HoldsExtractedDisc(root, ""));

    const std::array candidates = {root};
    CHECK(LocateDisc(candidates, "SLUS_004.22") == nullptr);
    auto disc = LocateDisc(candidates, "SLPS_009.90");
    CHECK(disc != nullptr);
    if (!disc)
    {
        fs::remove_all(root);
        return;
    }

    const std::array<std::uint32_t, 3> slot_lbas = {kStreamLba, kCnfLba, kExeLba};
    disc->BindSlotLbas(slot_lbas);
    const auto exe = disc->Find("\\slps_009.90;1");
    CHECK(exe && exe->lba == kExeLba && exe->size == ExeBytes().size());
    CHECK(disc->ReadFile("SLPS_009.90") == ExeBytes());
    CHECK(!disc->Find("SLUS_004.22"));
    disc.reset();
    fs::remove_all(root);
}

class CMemoryDiscFiles final : public IDiscFileSystem
{
public:
    [[nodiscard]] std::vector<DiscFileEntry> Files() const override
    {
        return {
            {.path = "BIN/ETC/START.EMI", .size = kSectorSize + 1U},
            {.path = "SYSTEM.CNF", .size = static_cast<std::uint32_t>(kCnf.size())},
            {.path = "SLUS_004.22", .size = kSectorSize + 100U},
        };
    }

    std::size_t ReadAt(std::string_view path, std::uint64_t offset,
                       std::span<std::uint8_t> out) override
    {
        std::vector<std::uint8_t> bytes;
        if (path == "BIN/ETC/START.EMI")
        {
            bytes.assign(kSectorSize + 1U, kStreamFill);
        }
        else if (path == "SYSTEM.CNF")
        {
            bytes = Bytes(kCnf);
        }
        else if (path == "SLUS_004.22")
        {
            bytes = ExeBytes();
        }
        if (offset >= bytes.size())
        {
            return 0U;
        }
        const auto start = static_cast<std::size_t>(offset);
        const auto count = std::min(out.size(), bytes.size() - start);
        std::copy_n(bytes.data() + start, count, out.data());
        return count;
    }

    [[nodiscard]] std::string Describe() const override { return "memory disc"; }
};

void CheckVirtualFileDisc()
{
    auto disc = OpenFileDisc(std::make_unique<CMemoryDiscFiles>(), "SLUS_004.22");
    CHECK(disc != nullptr);
    if (!disc)
    {
        return;
    }
    CHECK(disc->Describe() == "memory disc");
    CHECK(disc->ReadFile("system.cnf") == Bytes(kCnf));

    const std::array<std::uint32_t, 3> slots = {kStreamLba, kCnfLba, kExeLba};
    disc->BindSlotLbas(slots);
    const auto emi = disc->Find("bin/etc/start.emi;1");
    CHECK(emi && emi->lba == kStreamLba && emi->size == kSectorSize + 1U);
    const std::vector<std::uint8_t> expected(kSectorSize + 1U, kStreamFill);
    CHECK(disc->ReadFile("BIN/ETC/START.EMI") == expected);
    CHECK(disc->ReadFile("SLUS_004.22") == ExeBytes());
    CHECK(!disc->Find("BIN/ETC/MISSING.EMI"));
    std::array<std::uint8_t, kRawSectorSize> raw{};
    CHECK(disc->ReadSector(kStreamLba + 1U, raw.data()));
    CHECK(raw[24] == kStreamFill && raw[25] == 0U);
    CHECK(!disc->ReadSector(kStreamLba + 2U, raw.data()));
    CHECK(OpenFileDisc(nullptr, "SLUS_004.22") == nullptr);
}

void TestDiscSources()
{
    CheckVirtualFileDisc();
    CheckTree(true);
    CheckTree(false);
    CheckCustomBootExe();
    CheckCueImage();
    CheckBindSlotLbasBounds();
}
} // namespace

int RunDiscTest()
{
    TestDiscSources();
    if (g_failures != 0)
    {
        return 1;
    }
    std::printf("disc tests: all passed\n");
    return 0;
}

} // namespace psx::test
