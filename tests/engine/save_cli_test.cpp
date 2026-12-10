#include "game/save_codec.h"
#include "psx/memcard.h"

#include "../test_util.h"
#include "core/endian.h"
#include "core/fs.h"
#include "engine/save_cli.h"
#include "machine/save_codec.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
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

std::vector<std::uint8_t> BuildSampleCard()
{
    std::vector<std::uint8_t> card;
    psx::FormatBlankMemCard(card);
    psx::WriteMemCardSlotEntry(card, 2, "BASLUS-00422BOF30001");

    auto block = std::span(card).subspan(2U * psx::kMemCardBlockSize, psx::kMemCardBlockSize);
    block[0] = 'S';
    block[1] = 'C';
    core::WriteLe32(block.data() + kZennyOffset, kInitialZenny);
    block[kLevelOffset] = kInitialLevel;
    core::WriteLe32(block.data() + kExpOffset, kInitialExp);
    bof3::UpdateBof3SaveChecksum(block);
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
    machine::SaveFormat format;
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

    const auto& codec = bof3::Bof3SaveSlotCodec();
    std::string err;
    CHECK(core::WriteFileAtomic(mcr, BuildSampleCard(), &err));
    CHECK(ExportMcrSlot(codec, mcr, exported, spec.export_slot, spec.format, err));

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

    CHECK(ImportMcrSlot(codec, out_mcr, exported, spec.import_slot, spec.format, err));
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
        CHECK(bof3::VerifyBof3SaveChecksum(block));
    }
    fs::remove_all(dir);
}

void TestSaveCliRoundTrips()
{
    static constexpr std::array<RoundTripSpec, 2> kSpecs = {{
        {
            .tag = "bof3-save-cli-toml",
            .exported_name = "slot2.toml",
            .out_mcr_name = "card1_out.mcr",
            .export_slot = 0,
            .import_slot = 2,
            .format = machine::SaveFormat::Toml,
            .find_zenny = "zenny = 12345",
            .replace_zenny = "zenny = 999999",
            .find_level = "level = 7",
            .replace_level = "level = 42",
            .check_level_and_exp = true,
        },
        {
            .tag = "bof3-save-cli-json",
            .exported_name = "slot2.json",
            .out_mcr_name = "card1_json.mcr",
            .export_slot = 2,
            .import_slot = 1,
            .format = machine::SaveFormat::Json,
            .find_zenny = "\"zenny\": 12345",
            .replace_zenny = "\"zenny\": 999999",
            .find_level = "",
            .replace_level = "",
            .check_level_and_exp = false,
        },
    }};
    for (const RoundTripSpec& spec : kSpecs)
    {
        TestFormatRoundTrip(spec);
    }
}

void TestCodecAndMultiBlockHardening()
{
    const auto& codec = bof3::Bof3SaveSlotCodec();
    std::vector<std::uint8_t> block(psx::kMemCardBlockSize, 0U);
    int slot = 1;
    std::string filename;
    std::string err;
    CHECK(codec.ImportBlock("slot = 1\nfilename = \"TEST\"\n", machine::SaveFormat::Toml, block,
                            slot, filename, err));
    CHECK(codec.ImportBlock("{\"slot\": 1, \"filename\": \"TEST\"}", machine::SaveFormat::Json,
                            block, slot, filename, err));

    const std::string escaped_json =
        codec.ExportBlock(block, 1, R"(BASLUS-"QUOTED"\01)", machine::SaveFormat::Json);
    std::vector<std::uint8_t> decoded(psx::kMemCardBlockSize, 0U);
    int dec_slot = 0;
    std::string dec_name;
    CHECK(codec.ImportBlock(escaped_json, machine::SaveFormat::Json, decoded, dec_slot, dec_name,
                            err));
    CHECK(dec_name == "BASLUS-\"QUOTED\"\\01");

    const fs::path dir = test_util::MakeTempDir("bof3-save-cli-multiblock");
    const fs::path mcr = dir / "multi.mcr";
    const fs::path exported = dir / "slot2.toml";
    CHECK(core::WriteFileAtomic(mcr, BuildSampleCard(), &err));
    CHECK(ExportMcrSlot(codec, mcr, exported, 2, machine::SaveFormat::Toml, err));

    psx::ConfigureMemCards(dir);
    std::vector<std::uint8_t> multi_card;
    psx::FormatBlankMemCard(multi_card);
    psx::WriteMemCardSlotEntry(multi_card, 1, "MULTI-HEAD");
    multi_card[psx::kMemCardFrameSize + 8U] = 1U;
    multi_card[psx::kMemCardFrameSize + 9U] = 0U;
    multi_card[psx::kMemCardFrameSize + 127U] =
        psx::MemCardFrameChecksum(std::span<const std::uint8_t, psx::kMemCardFrameSize>(
            multi_card.data() + psx::kMemCardFrameSize, psx::kMemCardFrameSize));
    std::array<std::uint8_t, psx::kMemCardFrameSize> cont{};
    core::WriteLe32(cont.data(), 0x53U);
    cont[8] = 0xFFU;
    cont[9] = 0xFFU;
    cont[127] = psx::MemCardFrameChecksum(cont);
    std::ranges::copy(cont, multi_card.begin() + (2 * psx::kMemCardFrameSize));
    CHECK(core::WriteFileAtomic(mcr, multi_card, &err));
    CHECK(!ImportMcrSlot(codec, mcr, exported, 1, machine::SaveFormat::Toml, err));
    CHECK(!ImportMcrSlot(codec, mcr, exported, 2, machine::SaveFormat::Toml, err));
    psx::ConfigureMemCards({});
    fs::remove_all(dir);
}

} // namespace

int RunSaveCliTest()
{
    TestSaveCliRoundTrips();
    TestCodecAndMultiBlockHardening();
    return g_failures == 0 ? 0 : 1;
}

} // namespace engine::test
