#include "psx/memcard.h"

#include "core/endian.h"
#include "core/fs.h"
#include "engine/save_cli.h"

#include <chrono>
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

fs::path TempDir(const char* name)
{
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const fs::path dir =
        fs::temp_directory_path() / (std::string(name) + "-" + std::to_string(stamp));
    fs::remove_all(dir);
    fs::create_directories(dir);
    return dir;
}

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

void TestTomlRoundTripAndChecksum()
{
    const fs::path dir = TempDir("bof3-save-cli-toml");
    const fs::path mcr = dir / "card1.mcr";
    const fs::path exported = dir / "slot2.toml";
    const fs::path out_mcr = dir / "card1_out.mcr";

    std::string err;
    CHECK(core::WriteFileAtomic(mcr, BuildSampleCard(), &err));
    CHECK(ExportMcrSlot(mcr, exported, 0, SaveFormat::Toml, err));

    auto raw_toml = core::ReadFileBytes(exported, &err);
    CHECK(raw_toml.has_value());
    if (!raw_toml)
    {
        fs::remove_all(dir);
        return;
    }
    std::string text(reinterpret_cast<const char*>(raw_toml->data()), raw_toml->size());
    CHECK(text.find("zenny = 12345") != std::string::npos);
    CHECK(text.find("level = 7") != std::string::npos);

    ReplaceOnce(text, "zenny = 12345", "zenny = 999999");
    ReplaceOnce(text, "level = 7", "level = 42");
    CHECK(
        core::WriteFileAtomic(exported,
                              std::span<const std::uint8_t>(
                                  reinterpret_cast<const std::uint8_t*>(text.data()), text.size()),
                              &err));

    CHECK(ImportMcrSlot(out_mcr, exported, 2, SaveFormat::Toml, err));
    const auto updated = core::ReadFileBytes(out_mcr, &err);
    CHECK(updated.has_value());
    if (updated)
    {
        CHECK(updated->size() == psx::kMemCardSize);
        const auto block =
            std::span(*updated).subspan(2U * psx::kMemCardBlockSize, psx::kMemCardBlockSize);
        CHECK(core::ReadLe32(block.data() + kZennyOffset) == kEditedZenny);
        CHECK(block[kLevelOffset] == kEditedLevel);
        CHECK(core::ReadLe32(block.data() + kExpOffset) == kInitialExp);
        CHECK(VerifyBof3SaveChecksum(block));
    }
    fs::remove_all(dir);
}

void TestJsonRoundTrip()
{
    const fs::path dir = TempDir("bof3-save-cli-json");
    const fs::path mcr = dir / "card1.mcr";
    const fs::path exported = dir / "slot2.json";
    const fs::path out_mcr = dir / "card1_json.mcr";

    const auto card = BuildSampleCard();
    std::string err;
    CHECK(core::WriteFileAtomic(mcr, card, &err));
    CHECK(ExportMcrSlot(mcr, exported, 2, SaveFormat::Json, err));

    auto raw_json = core::ReadFileBytes(exported, &err);
    CHECK(raw_json.has_value());
    if (!raw_json)
    {
        fs::remove_all(dir);
        return;
    }
    std::string text(reinterpret_cast<const char*>(raw_json->data()), raw_json->size());
    CHECK(text.find("\"zenny\": 12345") != std::string::npos);

    const std::size_t zpos = text.find("\"zenny\": 12345");
    if (zpos != std::string::npos)
    {
        text.replace(zpos, std::string("\"zenny\": 12345").size(), "\"zenny\": 999999");
    }
    CHECK(
        core::WriteFileAtomic(exported,
                              std::span<const std::uint8_t>(
                                  reinterpret_cast<const std::uint8_t*>(text.data()), text.size()),
                              &err));

    CHECK(ImportMcrSlot(out_mcr, exported, 1, SaveFormat::Json, err));
    const auto updated = core::ReadFileBytes(out_mcr, &err);
    CHECK(updated.has_value());
    if (updated)
    {
        const auto block =
            std::span(*updated).subspan(1U * psx::kMemCardBlockSize, psx::kMemCardBlockSize);
        CHECK(core::ReadLe32(block.data() + kZennyOffset) == kEditedZenny);
        CHECK(VerifyBof3SaveChecksum(block));
    }

    fs::remove_all(dir);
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
