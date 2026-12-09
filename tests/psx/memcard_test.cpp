#include "psx/backend.h"
#include "psx/memcard.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <kernel.h>
#include <romio.h>
#include <span>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

// NOLINTBEGIN(bugprone-reserved-identifier,readability-identifier-naming)
extern "C"
{
    void _bu_init(void);
    std::int32_t _card_info(std::int32_t chan);
    std::int32_t _card_load(std::int32_t chan);
    std::uint32_t _card_chan(void);
    std::int32_t _card_read(std::int32_t chan, std::int32_t block, unsigned char* buf);
    std::int32_t _card_write(std::int32_t chan, std::int32_t block, unsigned char* buf);
    std::int32_t _card_sector_write(std::int32_t chan, std::int32_t block, unsigned char* buf);
    struct DIRENTRY* my_firstfile(const char* dir_path, struct DIRENTRY* first_entry);
    struct DIRENTRY* my_nextfile(struct DIRENTRY* out_entry);
    std::int32_t my_erase(const char* path);
    std::int32_t my_format(const char* fs);
}
// NOLINTEND(bugprone-reserved-identifier,readability-identifier-naming)

#define CHECK(expr) ::psx::test::Check((expr), #expr, __FILE__, __LINE__)

namespace psx::test
{
namespace
{

int g_failures = 0;
std::vector<std::pair<unsigned int, unsigned int>> g_events;

void Check(bool ok, const char* what, const char* file, int line)
{
    if (ok)
    {
        return;
    }
    std::fprintf(stderr, "%s:%d: FAILED: %s\n", file, line, what);
    ++g_failures;
}

std::uint16_t ReadU16(const std::uint8_t* ptr)
{
    return static_cast<std::uint16_t>(ptr[0]) |
           static_cast<std::uint16_t>(static_cast<std::uint16_t>(ptr[1]) << 8U);
}

std::uint32_t ReadU32(const std::uint8_t* ptr)
{
    return static_cast<std::uint32_t>(ptr[0]) | (static_cast<std::uint32_t>(ptr[1]) << 8U) |
           (static_cast<std::uint32_t>(ptr[2]) << 16U) |
           (static_cast<std::uint32_t>(ptr[3]) << 24U);
}

bool HasValidChecksum(std::span<const std::uint8_t> card, std::size_t frame)
{
    const auto slice = card.subspan(frame * kMemCardFrameSize, kMemCardFrameSize);
    const std::span<const std::uint8_t, kMemCardFrameSize> fixed(slice.data(), kMemCardFrameSize);
    return slice[kMemCardFrameSize - 1] == MemCardFrameChecksum(fixed);
}

void TestFreshFormatAndChecksums()
{
    ConfigureMemCards({});
    _bu_init();
    const auto card0 = MemCardData(0);
    CHECK(card0.size() == kMemCardSize);
    CHECK(card0[0] == 'M' && card0[1] == 'C');
    CHECK(HasValidChecksum(card0, 0));
    CHECK(HasValidChecksum(card0, 63));
    CHECK(card0[63 * kMemCardFrameSize] == 'M' && card0[(63 * kMemCardFrameSize) + 1] == 'C');
    for (std::size_t slot = 0; slot < kMemCardSlotCount; ++slot)
    {
        const std::uint8_t* entry = card0.data() + ((slot + 1) * kMemCardFrameSize);
        CHECK(ReadU32(entry) == 0xA0U);
        CHECK(ReadU16(entry + 8) == 0xFFFFU);
        CHECK(HasValidChecksum(card0, slot + 1));
    }
    for (std::size_t frame = 16; frame < 36; ++frame)
    {
        const std::uint8_t* entry = card0.data() + (frame * kMemCardFrameSize);
        CHECK(ReadU32(entry) == 0xFFFFFFFFU);
        CHECK(HasValidChecksum(card0, frame));
    }
}

void TestMultiBlockReadWriteAndDirectory()
{
    ConfigureMemCards({});
    const int fd = PsxBackend_Open("bu00:BASLUS-00422BOF3", (3 << 16) | FCREAT);
    CHECK(fd >= 0);

    std::array<char, 9000> payload{};
    for (std::size_t i = 0; i < payload.size(); ++i)
    {
        payload[i] = static_cast<char>((i * 31U + 7U) & 0xFFU);
    }
    CHECK(PsxBackend_Lseek(fd, 8000, SEEK_SET) == 8000U);
    CHECK(PsxBackend_Write(fd, payload.data(), static_cast<int>(payload.size())) ==
          static_cast<int>(payload.size()));
    CHECK(PsxBackend_Close(fd) == 0);

    const auto card = MemCardData(0);
    CHECK(ReadU32(card.data() + kMemCardFrameSize) == 0x51U);
    CHECK(ReadU32(card.data() + kMemCardFrameSize + 4) == 3U * kMemCardBlockSize);
    CHECK(ReadU16(card.data() + kMemCardFrameSize + 8) == 1U);
    CHECK(ReadU32(card.data() + (2 * kMemCardFrameSize)) == 0x52U);
    CHECK(ReadU16(card.data() + (2 * kMemCardFrameSize) + 8) == 2U);
    CHECK(ReadU32(card.data() + (3 * kMemCardFrameSize)) == 0x53U);
    CHECK(ReadU16(card.data() + (3 * kMemCardFrameSize) + 8) == 0xFFFFU);
    CHECK(HasValidChecksum(card, 1) && HasValidChecksum(card, 2) && HasValidChecksum(card, 3));

    const int rfd = PsxBackend_Open("bu00:BASLUS-00422BOF3", FREAD);
    CHECK(rfd >= 0);
    std::array<char, 9000> verify{};
    CHECK(PsxBackend_Lseek(rfd, 8000, SEEK_SET) == 8000U);
    CHECK(PsxBackend_Read(rfd, verify.data(), static_cast<long>(verify.size())) ==
          static_cast<long>(verify.size()));
    CHECK(PsxBackend_Close(rfd) == 0);
    CHECK(verify == payload);
}

void TestListingCapacityAndFragmentedErase()
{
    ConfigureMemCards({});
    const int fd1 = PsxBackend_Open("bu00:BASLUS-00422A", (2 << 16) | FCREAT);
    const int fd2 = PsxBackend_Open("bu00:OTHER-SAVE", (1 << 16) | FCREAT);
    CHECK(fd1 >= 0 && fd2 >= 0);
    CHECK(PsxBackend_Close(fd1) == 0 && PsxBackend_Close(fd2) == 0);

    // Duplicate FCREAT without FTRUNC fails; requesting more than 12 remaining blocks fails.
    CHECK(PsxBackend_Open("bu00:BASLUS-00422A", (1 << 16) | FCREAT) == -1);
    CHECK(PsxBackend_Open("bu00:TOO-BIG", (13 << 16) | FCREAT) == -1);

    struct DIRENTRY dir
    {
    };

    char pattern_all[] = "bu00:*";
    CHECK(my_firstfile(pattern_all, &dir) == &dir);
    CHECK(std::string_view(dir.name) == "BASLUS-00422A");
    CHECK(std::cmp_equal(dir.size, 2U * kMemCardBlockSize));
    CHECK(my_nextfile(&dir) == &dir);
    CHECK(std::string_view(dir.name) == "OTHER-SAVE");
    CHECK(my_nextfile(&dir) == nullptr);

    char pattern_prefix[] = "bu00:BASLUS*";
    CHECK(my_firstfile(pattern_prefix, &dir) == &dir);
    CHECK(std::string_view(dir.name) == "BASLUS-00422A");
    CHECK(my_nextfile(&dir) == nullptr);

    // Erase the first 2-block file and allocate a 3-block file spanning slots 0, 1, 3.
    char erase_path[] = "bu00:BASLUS-00422A";
    CHECK(my_erase(erase_path) == 1);
    const int fd3 = PsxBackend_Open("bu00:FRAG-FILE", (3 << 16) | FCREAT);
    CHECK(fd3 >= 0);
    CHECK(PsxBackend_Close(fd3) == 0);
    const auto card = MemCardData(0);
    CHECK(ReadU16(card.data() + kMemCardFrameSize + 8) == 1U);
    CHECK(ReadU16(card.data() + (2 * kMemCardFrameSize) + 8) == 3U);
    CHECK(ReadU16(card.data() + (4 * kMemCardFrameSize) + 8) == 0xFFFFU);
}

void TestDiskPersistenceRoundTrip()
{
    const std::filesystem::path dir =
        std::filesystem::temp_directory_path() / "bof3-memcard-roundtrip-test";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    ConfigureMemCards(dir);

    const int fd0 = PsxBackend_Open("bu00:BASLUS-00422S0", (2 << 16) | FCREAT);
    const int fd1 = PsxBackend_Open("bu10:BASLUS-00422S1", (1 << 16) | FCREAT);
    CHECK(fd0 >= 0 && fd1 >= 0);
    char msg0[] = "BOF3-SLOT0-DATA";
    char msg1[] = "BOF3-SLOT1-DATA";
    CHECK(PsxBackend_Write(fd0, msg0, static_cast<int>(sizeof(msg0))) ==
          static_cast<int>(sizeof(msg0)));
    CHECK(PsxBackend_Write(fd1, msg1, static_cast<int>(sizeof(msg1))) ==
          static_cast<int>(sizeof(msg1)));
    CHECK(PsxBackend_Close(fd0) == 0 && PsxBackend_Close(fd1) == 0);

    CHECK(std::filesystem::file_size(dir / "card1.mcr", ec) == kMemCardSize);
    CHECK(std::filesystem::file_size(dir / "card2.mcr", ec) == kMemCardSize);
    CHECK(!std::filesystem::exists(dir / "card1.mcr.tmp", ec));

    // Reload from disk and verify exact contents survived.
    ResetMemCards();
    const int r0 = PsxBackend_Open("bu00:BASLUS-00422S0", FREAD);
    const int r1 = PsxBackend_Open("bu10:BASLUS-00422S1", FREAD);
    CHECK(r0 >= 0 && r1 >= 0);
    std::array<char, sizeof(msg0)> out0{};
    std::array<char, sizeof(msg1)> out1{};
    CHECK(PsxBackend_Read(r0, out0.data(), static_cast<long>(out0.size())) ==
          static_cast<long>(out0.size()));
    CHECK(PsxBackend_Read(r1, out1.data(), static_cast<long>(out1.size())) ==
          static_cast<long>(out1.size()));
    CHECK(PsxBackend_Close(r0) == 0 && PsxBackend_Close(r1) == 0);
    CHECK(std::string_view(out0.data()) == msg0);
    CHECK(std::string_view(out1.data()) == msg1);

    ConfigureMemCards({});
    std::filesystem::remove_all(dir, ec);
}

void TestCardEventsAndRawSectors()
{
    ConfigureMemCards({});
    g_events.clear();
    CHECK(_card_info(0x00) == 1);
    CHECK(_card_chan() == 0x00U);
    CHECK(g_events.size() == 2);
    CHECK(g_events[0] ==
          std::pair(static_cast<unsigned int>(SwCARD), static_cast<unsigned int>(EvSpIOE)));
    CHECK(g_events[1] ==
          std::pair(static_cast<unsigned int>(HwCARD), static_cast<unsigned int>(EvSpIOE)));

    g_events.clear();
    CHECK(_card_load(0x01) == 1); // Multitap slot 1 times out.
    CHECK(g_events.size() == 2);
    CHECK(g_events[0].second == static_cast<unsigned int>(EvSpTIMOUT));

    // _card_clear calls _card_write(chan, 0x3F, nullptr).
    CHECK(_card_write(0x00, 0x3F, nullptr) == 1);

    std::array<unsigned char, kMemCardFrameSize> sector{};
    sector[0] = 0x42;
    sector[1] = 0x99;
    CHECK(_card_sector_write(0x00, 64, sector.data()) == 1);
    std::array<unsigned char, kMemCardFrameSize> readback{};
    CHECK(_card_read(0x00, 64, readback.data()) == 1);
    CHECK(readback == sector);

    CHECK(ResolveSaveDir("/tmp/cfg", true).empty());
    CHECK(ResolveSaveDir("/tmp/cfg", false) == std::filesystem::path("/tmp/cfg/saves"));
}

constexpr int kRawModeRead = 1;
constexpr int kRawModeWrite = 2;
constexpr int kRawModeCreate = 0x200;
constexpr std::size_t kAlignedSaveSize = 0x1300U;
constexpr std::size_t kHeaderSize = 0x200U;
constexpr std::size_t kChecksumOffset = 0x270U;
constexpr std::size_t kChecksumLength = 0x10B0U;
constexpr std::size_t kSlotRowAlignedOffset = 0xE80U;
constexpr std::size_t kSlotRowReadSize = 0x80U;
constexpr std::size_t kSlotRowInAligned = 0x20U;
constexpr std::size_t kSlotRowSize = 0x1CU;

std::uint16_t ComputeSaveChecksum(const std::array<char, kAlignedSaveSize>& image)
{
    std::uint32_t sum = 0;
    for (std::size_t i = 0; i < kChecksumLength; ++i)
    {
        sum += static_cast<std::uint8_t>(image[kHeaderSize + i]);
    }
    return static_cast<std::uint16_t>(sum & 0xFFFFU);
}

std::array<char, kAlignedSaveSize> BuildSaveImage(std::uint8_t level)
{
    std::array<char, kAlignedSaveSize> image{};
    image[0] = 'S';
    image[1] = 'C';
    image[2] = 0x13;
    image[3] = 1;
    const char title[] = "BOF3-01/02/03";
    std::memcpy(image.data() + 4, title, sizeof(title));
    for (std::size_t i = 0x60U; i < kHeaderSize; ++i)
    {
        image[i] = static_cast<char>((i * 17U + 3U) & 0xFFU);
    }
    const char leader_name[] = "Ryu";
    std::memcpy(image.data() + kSlotRowAlignedOffset + kSlotRowInAligned, leader_name,
                sizeof(leader_name));
    image[kSlotRowAlignedOffset + kSlotRowInAligned + 8U] = static_cast<char>(level);
    image[kSlotRowAlignedOffset + kSlotRowInAligned + 0x16U] = 0;
    image[kSlotRowAlignedOffset + kSlotRowInAligned + 0x17U] = static_cast<char>(0xFF);
    image[kSlotRowAlignedOffset + kSlotRowInAligned + 0x18U] = static_cast<char>(0xFF);
    const std::uint16_t sum = ComputeSaveChecksum(image);
    image[kChecksumOffset] = static_cast<char>(sum & 0xFFU);
    image[kChecksumOffset + 1U] = static_cast<char>((sum >> 8U) & 0xFFU);
    return image;
}

void VerifyCardImageLayout(std::span<const std::uint8_t> card, std::string_view expected_name)
{
    CHECK(card[0] == 'M' && card[1] == 'C');
    CHECK(HasValidChecksum(card, 0));
    CHECK(HasValidChecksum(card, 63));
    CHECK(std::memcmp(card.data(), card.data() + (63U * kMemCardFrameSize), kMemCardFrameSize) ==
          0);
    const std::uint8_t* dir0 = card.data() + kMemCardFrameSize;
    CHECK(ReadU32(dir0) == 0x51U);
    CHECK(ReadU32(dir0 + 4) == kMemCardBlockSize);
    CHECK(ReadU16(dir0 + 8) == 0xFFFFU);
    CHECK(std::string_view(reinterpret_cast<const char*>(dir0 + 0x0A)) == expected_name);
    CHECK(HasValidChecksum(card, 1));
    for (std::size_t slot = 1; slot < kMemCardSlotCount; ++slot)
    {
        CHECK(ReadU32(card.data() + ((slot + 1U) * kMemCardFrameSize)) == 0xA0U);
        CHECK(HasValidChecksum(card, slot + 1U));
    }
}

void VerifyGameSaveReadback(const char* save_path, const std::array<char, kAlignedSaveSize>& image)
{
    struct DIRENTRY entry
    {
    };

    char pattern[] = "bu00:*";
    CHECK(my_firstfile(pattern, &entry) == &entry);
    CHECK(std::string_view(entry.name) == "BASLUS-00422BOF300");
    CHECK(std::cmp_equal(entry.size, kMemCardBlockSize));
    CHECK(my_nextfile(&entry) == nullptr);

    const int row_fd = PsxBackend_Open(save_path, kRawModeRead);
    CHECK(row_fd >= 0);
    std::array<char, kSlotRowReadSize> row_buf{};
    CHECK(PsxBackend_Lseek(row_fd, static_cast<unsigned int>(kSlotRowAlignedOffset), SEEK_SET) ==
          kSlotRowAlignedOffset);
    CHECK(PsxBackend_Read(row_fd, row_buf.data(), static_cast<long>(row_buf.size())) ==
          static_cast<long>(row_buf.size()));
    CHECK(PsxBackend_Close(row_fd) == 0);
    CHECK(std::memcmp(row_buf.data() + kSlotRowInAligned,
                      image.data() + kSlotRowAlignedOffset + kSlotRowInAligned, kSlotRowSize) == 0);

    const int full_fd = PsxBackend_Open(save_path, kRawModeRead);
    CHECK(full_fd >= 0);
    std::array<char, kAlignedSaveSize> readback{};
    CHECK(PsxBackend_Lseek(full_fd, 0U, SEEK_SET) == 0U);
    CHECK(PsxBackend_Read(full_fd, readback.data(), static_cast<long>(readback.size())) ==
          static_cast<long>(readback.size()));
    CHECK(PsxBackend_Close(full_fd) == 0);
    CHECK(readback == image);

    const std::uint16_t stored_sum =
        ReadU16(reinterpret_cast<const std::uint8_t*>(readback.data() + kChecksumOffset));
    readback[kChecksumOffset] = 0;
    readback[kChecksumOffset + 1U] = 0;
    CHECK(ComputeSaveChecksum(readback) == stored_sum);
}

void WriteGameSaveFile(const char* save_path, const std::array<char, kAlignedSaveSize>& image)
{
    const int write_fd = PsxBackend_Open(save_path, kRawModeWrite);
    CHECK(write_fd >= 0);
    CHECK(PsxBackend_Lseek(write_fd, 0U, SEEK_SET) == 0U);
    CHECK(PsxBackend_Write(write_fd, const_cast<char*>(image.data()),
                           static_cast<int>(image.size())) == static_cast<int>(image.size()));
    CHECK(PsxBackend_Close(write_fd) == 0);
}

void TestGameSavePathRoundTripAndCardFormat()
{
    const std::filesystem::path dir =
        std::filesystem::temp_directory_path() / "bof3-memcard-game-save-path-test" / "nested";
    std::error_code ec;
    std::filesystem::remove_all(dir.parent_path(), ec);
    ConfigureMemCards(dir);
    _bu_init();

    g_events.clear();
    CHECK(_card_info(0x00) == 1);
    CHECK(_card_load(0x00) == 1);
    CHECK(g_events.size() == 4);

    const char* save_path = "bu00:BASLUS-00422BOF300";
    const int create_fd = PsxBackend_Open(save_path, (1 << 16) | kRawModeCreate);
    CHECK(create_fd >= 0);
    CHECK(PsxBackend_Close(create_fd) == 0);

    const int probe_fd = PsxBackend_Open(save_path, kRawModeRead);
    CHECK(probe_fd >= 0);
    std::array<char, kMemCardFrameSize> probe_buf{};
    CHECK(PsxBackend_Lseek(probe_fd, 0U, SEEK_SET) == 0U);
    CHECK(PsxBackend_Read(probe_fd, probe_buf.data(), 0) == 0);
    CHECK(PsxBackend_Close(probe_fd) == 0);

    const auto image = BuildSaveImage(12U);
    WriteGameSaveFile(save_path, image);

    const std::filesystem::path mcr_path = dir / "card1.mcr";
    CHECK(std::filesystem::exists(mcr_path, ec));
    CHECK(std::filesystem::file_size(mcr_path, ec) == kMemCardSize);

    ResetMemCards();
    VerifyCardImageLayout(MemCardData(0), "BASLUS-00422BOF300");
    VerifyGameSaveReadback(save_path, image);

    const int probe_ow = PsxBackend_Open(save_path, kRawModeRead);
    CHECK(probe_ow >= 0);
    CHECK(PsxBackend_Read(probe_ow, probe_buf.data(), static_cast<long>(probe_buf.size())) ==
          static_cast<long>(probe_buf.size()));
    CHECK(PsxBackend_Close(probe_ow) == 0);

    const auto updated = BuildSaveImage(25U);
    WriteGameSaveFile(save_path, updated);
    ResetMemCards();
    VerifyGameSaveReadback(save_path, updated);

    ConfigureMemCards({});
    std::filesystem::remove_all(dir.parent_path(), ec);
}

} // namespace
} // namespace psx::test

// NOLINTBEGIN(readability-identifier-naming)
extern "C" void PsxBackend_KernelRaise(unsigned int desc, unsigned int spec)
{
    psx::test::g_events.emplace_back(desc, spec);
}

// NOLINTEND(readability-identifier-naming)

int main()
{
    psx::test::TestFreshFormatAndChecksums();
    psx::test::TestMultiBlockReadWriteAndDirectory();
    psx::test::TestListingCapacityAndFragmentedErase();
    psx::test::TestDiskPersistenceRoundTrip();
    psx::test::TestCardEventsAndRawSectors();
    psx::test::TestGameSavePathRoundTripAndCardFormat();
    return psx::test::g_failures == 0 ? 0 : 1;
}
