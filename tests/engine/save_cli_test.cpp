#include "psx/memcard.h"

#include "../test_util.h"
#include "core/endian.h"
#include "core/fs.h"
#include "engine/save_cli.h"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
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

namespace fs = std::filesystem;

constexpr std::uint32_t kInitialZenny = 12345U;
constexpr std::uint32_t kEditedZenny = 999999U;
constexpr std::uint8_t kInitialLevel = 7U;
constexpr std::uint8_t kEditedLevel = 42U;
constexpr std::uint32_t kInitialExp = 2500U;
constexpr std::size_t kZennyOffset = 0x878U;
constexpr std::size_t kLevelOffset = 0xEA8U;
constexpr std::size_t kExpOffset = 0xEB0U;
constexpr std::size_t kDirNameOffset = 0x0AU;
constexpr std::size_t kDirSizeOffset = 0x04U;
constexpr std::size_t kDirNextOffset = 0x08U;
constexpr std::size_t kDirChecksumOffset = 0x7FU;
constexpr std::uint8_t kSlotInUse = 0x51U;
constexpr std::uint8_t kSlotFree = 0xA0U;
constexpr std::uint16_t kNextBlockNone = 0xFFFFU;

std::vector<std::uint8_t> BuildSampleCard()
{
    std::vector<std::uint8_t> card(psx::kMemCardSize, 0U);
    card[0] = 'M';
    card[1] = 'C';
    card[kDirChecksumOffset] = psx::MemCardFrameChecksum(
        std::span<const std::uint8_t, psx::kMemCardFrameSize>(card.data(), psx::kMemCardFrameSize));
    for (std::size_t s = 1U; s <= psx::kMemCardSlotCount; ++s)
    {
        std::uint8_t* frame = card.data() + (s * psx::kMemCardFrameSize);
        frame[0] = kSlotFree;
        core::WriteLe16(frame + kDirNextOffset, kNextBlockNone);
        frame[kDirChecksumOffset] = psx::MemCardFrameChecksum(
            std::span<const std::uint8_t, psx::kMemCardFrameSize>(frame, psx::kMemCardFrameSize));
    }

    // Populate slot 2 with a valid BOF3 save block.
    std::uint8_t* dir = card.data() + (2U * psx::kMemCardFrameSize);
    std::memset(dir, 0, psx::kMemCardFrameSize);
    dir[0] = kSlotInUse;
    core::WriteLe32(dir + kDirSizeOffset, static_cast<std::uint32_t>(psx::kMemCardBlockSize));
    core::WriteLe16(dir + kDirNextOffset, kNextBlockNone);
    constexpr char kName[] = "BASLUS-00422BOF30001";
    std::memcpy(dir + kDirNameOffset, kName, sizeof(kName) - 1U);
    dir[kDirChecksumOffset] = psx::MemCardFrameChecksum(
        std::span<const std::uint8_t, psx::kMemCardFrameSize>(dir, psx::kMemCardFrameSize));

    auto block = std::span(card).subspan(2U * psx::kMemCardBlockSize, psx::kMemCardBlockSize);
    block[0] = 'S';
    block[1] = 'C';
    core::WriteLe32(block.data() + kZennyOffset, kInitialZenny);
    block[kLevelOffset] = kInitialLevel;
    core::WriteLe32(block.data() + kExpOffset, kInitialExp);
    UpdateBof3SaveChecksum(block);
    return card;
}

void ReplaceOnce(std::string& text, std::string_view from, std::string_view to)
{
    if (const std::size_t pos = text.find(from); pos != std::string::npos)
    {
        text.replace(pos, from.size(), to);
    }
}

struct RoundTripSpec
{
    const char* tag;
    const char* exported_name;
    const char* out_mcr_name;
    int export_slot;
    int import_slot;
    SaveFormat format;
    std::string_view find_zenny;
    std::string_view replace_zenny;
    std::string_view find_level;
    std::string_view replace_level;
    bool check_level_and_exp;
};

void TestFormatRoundTrip(const RoundTripSpec& spec)
{
    const fs::path dir = test_util::MakeTempDir(spec.tag);
    const fs::path mcr = dir / "card1.mcr";
    const fs::path exported = dir / spec.exported_name;
    const fs::path out_mcr = dir / spec.out_mcr_name;

    std::string err;
    CHECK(core::WriteFileAtomic(mcr, BuildSampleCard(), &err));
    CHECK(ExportMcrSlot(mcr, exported, spec.export_slot, spec.format, err));

    auto raw = core::ReadFileBytes(exported, &err);
    CHECK(raw.has_value());
    if (!raw)
    {
        fs::remove_all(dir);
        return;
    }
    std::string text(reinterpret_cast<const char*>(raw->data()), raw->size());
    CHECK(text.find(spec.find_zenny) != std::string::npos);
    ReplaceOnce(text, spec.find_zenny, spec.replace_zenny);
    if (!spec.find_level.empty())
    {
        CHECK(text.find(spec.find_level) != std::string::npos);
        ReplaceOnce(text, spec.find_level, spec.replace_level);
    }
    CHECK(
        core::WriteFileAtomic(exported,
                              std::span<const std::uint8_t>(
                                  reinterpret_cast<const std::uint8_t*>(text.data()), text.size()),
                              &err));

    CHECK(ImportMcrSlot(out_mcr, exported, spec.import_slot, spec.format, err));
    const auto updated = core::ReadFileBytes(out_mcr, &err);
    CHECK(updated.has_value());
    if (updated)
    {
        CHECK(updated->size() == psx::kMemCardSize);
        const auto block = std::span(*updated).subspan(static_cast<std::size_t>(spec.import_slot) *
                                                           psx::kMemCardBlockSize,
                                                       psx::kMemCardBlockSize);
        CHECK(core::ReadLe32(block.data() + kZennyOffset) == kEditedZenny);
        if (spec.check_level_and_exp)
        {
            CHECK(block[kLevelOffset] == kEditedLevel);
            CHECK(core::ReadLe32(block.data() + kExpOffset) == kInitialExp);
        }
        CHECK(VerifyBof3SaveChecksum(block));
    }
    fs::remove_all(dir);
}

void TestTomlRoundTripAndChecksum()
{
    TestFormatRoundTrip(RoundTripSpec{
        .tag = "bof3-save-cli-toml",
        .exported_name = "slot2.toml",
        .out_mcr_name = "card1_out.mcr",
        .export_slot = 0,
        .import_slot = 2,
        .format = SaveFormat::Toml,
        .find_zenny = "zenny = 12345",
        .replace_zenny = "zenny = 999999",
        .find_level = "level = 7",
        .replace_level = "level = 42",
        .check_level_and_exp = true,
    });
}

void TestJsonRoundTrip()
{
    TestFormatRoundTrip(RoundTripSpec{
        .tag = "bof3-save-cli-json",
        .exported_name = "slot2.json",
        .out_mcr_name = "card1_json.mcr",
        .export_slot = 2,
        .import_slot = 1,
        .format = SaveFormat::Json,
        .find_zenny = "\"zenny\": 12345",
        .replace_zenny = "\"zenny\": 999999",
        .find_level = "",
        .replace_level = "",
        .check_level_and_exp = false,
    });
}

} // namespace

int RunSaveCliTest()
{
    TestTomlRoundTripAndChecksum();
    TestJsonRoundTrip();
    return g_failures == 0 ? 0 : 1;
}

} // namespace engine::test

int main()
{
    return engine::test::RunSaveCliTest();
}
