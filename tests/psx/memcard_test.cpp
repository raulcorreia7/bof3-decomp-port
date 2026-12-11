#include "psx/backend.h"
#include "psx/console.h"
#include "psx/event_sink.h"
#include "psx/memcard.h"
#include "psx/psyq/_abi.h"

#include "core/endian.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <kernel.h>
#include <optional>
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
    void _new_card(void);
    struct DIRENTRY* my_firstfile(const char* dir_path, struct DIRENTRY* first_entry);
    struct DIRENTRY* my_nextfile(struct DIRENTRY* out_entry);
    psx_long_t my_erase(char* path);
    psx_long_t my_format(char* fs);
}
// NOLINTEND(bugprone-reserved-identifier,readability-identifier-naming)

#define CHECK(expr) ::psx::test::Check((expr), #expr, __FILE__, __LINE__)

namespace psx::test
{
namespace
{

class CMemoryCardStore final : public ICardStore
{
public:
    CardReadStatus Read(int port, std::vector<std::uint8_t>& out) override
    {
        if (port < 0 || port >= kMemCardPortCount)
        {
            return CardReadStatus::Error;
        }
        const auto& slot = m_cards[static_cast<std::size_t>(port)];
        if (!slot)
        {
            return CardReadStatus::Missing;
        }
        out = *slot;
        return CardReadStatus::Ok;
    }

    bool Write(int port, std::span<const std::uint8_t> data) override
    {
        if (port < 0 || port >= kMemCardPortCount || m_fail_writes)
        {
            return false;
        }
        const auto idx = static_cast<std::size_t>(port);
        m_cards[idx] = std::vector<std::uint8_t>(data.begin(), data.end());
        ++m_write_counts[idx];
        return true;
    }

    void SetFailWrites(bool fail) noexcept { m_fail_writes = fail; }

    void SetRaw(int port, std::vector<std::uint8_t> bytes)
    {
        m_cards[static_cast<std::size_t>(port)] = std::move(bytes);
    }

    [[nodiscard]] const std::optional<std::vector<std::uint8_t>>& Raw(int port) const noexcept
    {
        return m_cards[static_cast<std::size_t>(port)];
    }

    [[nodiscard]] int WriteCount(int port) const noexcept
    {
        return m_write_counts[static_cast<std::size_t>(port)];
    }

private:
    std::array<std::optional<std::vector<std::uint8_t>>, kMemCardPortCount> m_cards{};
    std::array<int, kMemCardPortCount> m_write_counts{};
    bool m_fail_writes = false;
};

std::span<const std::uint8_t> MemCardData(int port)
{
    return ActiveConsole()->memcards.Data(port);
}

void ResetMemCards()
{
    ActiveConsole()->memcards.Reset();
}

void SetMemCardEventSink(IEventSink* sink)
{
    ActiveConsole()->memcards.SetEventSink(sink);
}

std::uint64_t MemCardPacedVBlanks() noexcept
{
    return ActiveConsole()->memcards.PacedVBlanks();
}

void ResetMemCardPacedVBlanks() noexcept
{
    ActiveConsole()->memcards.ResetPacedVBlanks();
}

int g_failures = 0;

void Check(bool ok, const char* what, const char* file, int line)
{
    if (ok)
    {
        return;
    }
    std::fprintf(stderr, "%s:%d: FAILED: %s\n", file, line, what);
    ++g_failures;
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
        CHECK(core::ReadLe32(entry) == 0xA0U);
        CHECK(core::ReadLe16(entry + 8) == 0xFFFFU);
        CHECK(HasValidChecksum(card0, slot + 1));
    }
    for (std::size_t frame = 16; frame < 36; ++frame)
    {
        const std::uint8_t* entry = card0.data() + (frame * kMemCardFrameSize);
        CHECK(core::ReadLe32(entry) == 0xFFFFFFFFU);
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
    CHECK(core::ReadLe32(card.data() + kMemCardFrameSize) == 0x51U);
    CHECK(core::ReadLe32(card.data() + kMemCardFrameSize + 4) == 3U * kMemCardBlockSize);
    CHECK(core::ReadLe16(card.data() + kMemCardFrameSize + 8) == 1U);
    CHECK(core::ReadLe32(card.data() + (2 * kMemCardFrameSize)) == 0x52U);
    CHECK(core::ReadLe16(card.data() + (2 * kMemCardFrameSize) + 8) == 2U);
    CHECK(core::ReadLe32(card.data() + (3 * kMemCardFrameSize)) == 0x53U);
    CHECK(core::ReadLe16(card.data() + (3 * kMemCardFrameSize) + 8) == 0xFFFFU);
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
    CHECK(core::ReadLe16(card.data() + kMemCardFrameSize + 8) == 1U);
    CHECK(core::ReadLe16(card.data() + (2 * kMemCardFrameSize) + 8) == 3U);
    CHECK(core::ReadLe16(card.data() + (4 * kMemCardFrameSize) + 8) == 0xFFFFU);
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

class CMemoryEventSink final : public IEventSink
{
public:
    void Raise(std::uint32_t desc, std::uint32_t spec) override
    {
        m_events.emplace_back(desc, spec);
    }

    void Clear() noexcept { m_events.clear(); }

    [[nodiscard]] const std::vector<std::pair<std::uint32_t, std::uint32_t>>&
    Events() const noexcept
    {
        return m_events;
    }

private:
    std::vector<std::pair<std::uint32_t, std::uint32_t>> m_events;
};

void TestCardEventsAndRawSectors()
{
    ConfigureMemCards({});
    CMemoryEventSink events;
    SetMemCardEventSink(&events);

    CHECK(_card_info(0x00) == 1);
    CHECK(_card_chan() == 0x00U);
    CHECK(events.Events().size() == 2);
    CHECK(events.Events()[0] ==
          std::pair(static_cast<std::uint32_t>(SwCARD), static_cast<std::uint32_t>(EvSpIOE)));
    CHECK(events.Events()[1] ==
          std::pair(static_cast<std::uint32_t>(HwCARD), static_cast<std::uint32_t>(EvSpIOE)));

    events.Clear();
    CHECK(_card_load(0x01) == 1); // Multitap slot 1 times out.
    CHECK(events.Events().size() == 2);
    CHECK(events.Events()[0].second == static_cast<std::uint32_t>(EvSpTIMOUT));

    // _card_clear calls _card_write(chan, 0x3F, nullptr).
    CHECK(_card_write(0x00, 0x3F, nullptr) == 1);

    std::array<unsigned char, kMemCardFrameSize> sector{};
    sector[0] = 0x42;
    sector[1] = 0x99;
    CHECK(_card_sector_write(0x00, 64, sector.data()) == 1);
    std::array<unsigned char, kMemCardFrameSize> readback{};
    CHECK(_card_read(0x00, 64, readback.data()) == 1);
    CHECK(readback == sector);

    SetMemCardEventSink(nullptr);
    CHECK(ResolveSaveDir("/tmp/cfg", true).empty());
    CHECK(ResolveSaveDir("/tmp/cfg", false) == std::filesystem::path("/tmp/cfg/saves"));
}

void TestMissingCardCreatesBlank()
{
    CMemoryCardStore store;
    SetMemCardStore(&store);

    const auto& card0 = store.Raw(0);
    const auto& card1 = store.Raw(1);
    CHECK(store.WriteCount(0) == 1 && store.WriteCount(1) == 1);
    CHECK(card0.has_value() && card0->size() == kMemCardSize);
    CHECK(card1.has_value() && card1->size() == kMemCardSize);
    if (card0.has_value())
    {
        CHECK((*card0)[0] == 'M' && (*card0)[1] == 'C');
    }

    SetMemCardStore(nullptr);
}

void TestCorruptCardFallback()
{
    CMemoryCardStore store;
    const std::vector<std::uint8_t> junk = {'C', 'O', 'R', 'R', 'U', 'P', 'T'};
    store.SetRaw(0, junk);

    SetMemCardStore(&store);
    const auto card0 = MemCardData(0);
    CHECK(card0.size() == kMemCardSize);
    CHECK(card0[0] == 'M' && card0[1] == 'C');
    CHECK(HasValidChecksum(card0, 0));
    CHECK(store.WriteCount(0) == 0);
    CHECK(store.Raw(0) == junk);

    SetMemCardStore(nullptr);
}

void TestPerFrameIoLatency()
{
    ConfigureMemCards({});
    ResetMemCardPacedVBlanks();

    CHECK(_card_info(0x00) == 1);
    CHECK(MemCardPacedVBlanks() == static_cast<std::uint64_t>(kMemCardInfoVBlanks));

    ResetMemCardPacedVBlanks();
    CHECK(_card_load(0x00) == 1);
    CHECK(MemCardPacedVBlanks() ==
          static_cast<std::uint64_t>(kMemCardLoadFrames * kMemCardReadFrameVBlanks));

    ResetMemCardPacedVBlanks();
    std::array<unsigned char, kMemCardFrameSize> frame{};
    CHECK(_card_read(0x00, 0, frame.data()) == 1);
    CHECK(MemCardPacedVBlanks() == static_cast<std::uint64_t>(kMemCardReadFrameVBlanks));

    ResetMemCardPacedVBlanks();
    CHECK(_card_write(0x00, 64, frame.data()) == 1);
    CHECK(MemCardPacedVBlanks() == static_cast<std::uint64_t>(kMemCardWriteFrameVBlanks));

    // One full 8 KiB save block (64 frames): 64 VBlanks to read, 128 VBlanks to write.
    const int fd = PsxBackend_Open("bu00:BASLUS-00422LAT", (1 << 16) | FCREAT);
    CHECK(fd >= 0);
    std::vector<char> block(kMemCardBlockSize, 0x5A);
    const auto block_bytes = static_cast<int>(block.size());
    ResetMemCardPacedVBlanks();
    CHECK(PsxBackend_Write(fd, block.data(), block_bytes) == block_bytes);
    CHECK(MemCardPacedVBlanks() == static_cast<std::uint64_t>(64 * kMemCardWriteFrameVBlanks));

    CHECK(PsxBackend_Lseek(fd, 0, SEEK_SET) == 0U);
    ResetMemCardPacedVBlanks();
    CHECK(PsxBackend_Read(fd, block.data(), block_bytes) == block_bytes);
    CHECK(MemCardPacedVBlanks() == static_cast<std::uint64_t>(64 * kMemCardReadFrameVBlanks));
    CHECK(PsxBackend_Close(fd) == 0);

    ResetMemCardPacedVBlanks();
    std::array<char, 6> dev{'b', 'u', '0', '0', ':', '\0'};
    CHECK(my_format(dev.data()) == 1);
    CHECK(MemCardPacedVBlanks() ==
          static_cast<std::uint64_t>(kMemCardFormatFrames * kMemCardWriteFrameVBlanks));
}

void TestEmptyPatternAndFull20CharName()
{
    ConfigureMemCards({});
    const int fd20 = PsxBackend_Open("bu00:BASLUS-00422BOF30001", (1 << 16) | FCREAT);
    CHECK(fd20 >= 0);
    CHECK(PsxBackend_Close(fd20) == 0);

    struct DIRENTRY dir
    {
    };

    char empty_pat[] = "bu00:";
    CHECK(my_firstfile(empty_pat, &dir) == &dir);
    CHECK(std::string_view(dir.name, 20) == "BASLUS-00422BOF30001");

    const int rfd20 = PsxBackend_Open("bu00:BASLUS-00422BOF30001", FREAD);
    CHECK(rfd20 >= 0);
    char bad_fs[] = "bu00:extra";
    CHECK(my_format(bad_fs) == 0);
    char erase20[] = "bu00:BASLUS-00422BOF30001";
    CHECK(my_erase(erase20) == 1);
    std::array<char, 8> buf{};
    CHECK(PsxBackend_Read(rfd20, buf.data(), 8) == -1);
}

void TestCapacityAndSectorHardening()
{
    ConfigureMemCards({});
    const int fd_a = PsxBackend_Open("bu00:KEEP-ME", (1 << 16) | FCREAT);
    const int fd_b = PsxBackend_Open("bu00:FILLER", (13 << 16) | FCREAT);
    CHECK(fd_a >= 0 && fd_b >= 0);
    CHECK(PsxBackend_Close(fd_a) == 0 && PsxBackend_Close(fd_b) == 0);

    CHECK(PsxBackend_Open("bu00:KEEP-ME", (3 << 16) | FCREAT | FTRUNC) == -1);
    const int verify_a = PsxBackend_Open("bu00:KEEP-ME", FREAD);
    CHECK(verify_a >= 0);
    CHECK(PsxBackend_Lseek(verify_a, 0, SEEK_END) == kMemCardBlockSize);
    CHECK(PsxBackend_Close(verify_a) == 0);

    std::array<unsigned char, kMemCardFrameSize> sec{};
    CHECK(_card_sector_write(0x01, 64, sec.data()) == 0);
    std::vector<std::uint8_t> card_copy(MemCardData(0).begin(), MemCardData(0).end());
    CHECK(IsMemCardImage(card_copy));
    card_copy[0] = 'X';
    CHECK(!IsMemCardImage(card_copy));

    std::vector<std::uint8_t> bad_snap(MemoryCards::SnapshotSize(), 0U);
    CHECK(!ActiveConsole()->memcards.RestoreSnapshot(bad_snap));
}

void TestDirtyFlushAndNewCardEvent()
{
    CMemoryCardStore store;
    SetMemCardStore(&store);
    CMemoryEventSink events;
    SetMemCardEventSink(&events);

    store.SetFailWrites(true);
    const int fd = PsxBackend_Open("bu00:DIRTY-SAVE", (1 << 16) | FCREAT);
    CHECK(fd >= 0);
    const int writes_before = store.WriteCount(0);
    store.SetFailWrites(false);
    ActiveConsole()->memcards.ReloadCard(0);
    CHECK(store.WriteCount(0) > writes_before);

    events.Clear();
    CHECK(_card_info(0x00) == 1);
    CHECK(events.Events().size() == 2 &&
          events.Events()[0].second == static_cast<std::uint32_t>(EvSpNEW));

    _new_card();
    CHECK(_card_write(0x00, 0x3F, nullptr) == 1);
    events.Clear();
    CHECK(_card_info(0x00) == 1);
    CHECK(events.Events().size() == 2 &&
          events.Events()[0].second == static_cast<std::uint32_t>(EvSpIOE));

    SetMemCardEventSink(nullptr);
    SetMemCardStore(nullptr);
}

} // namespace
} // namespace psx::test

namespace psx::test
{

int RunMemcardTest()
{
    TestFreshFormatAndChecksums();
    TestMultiBlockReadWriteAndDirectory();
    TestListingCapacityAndFragmentedErase();
    TestDiskPersistenceRoundTrip();
    TestCardEventsAndRawSectors();
    TestMissingCardCreatesBlank();
    TestCorruptCardFallback();
    TestPerFrameIoLatency();
    TestEmptyPatternAndFull20CharName();
    TestCapacityAndSectorHardening();
    TestDirtyFlushAndNewCardEvent();
    ConfigureMemCards({});
    return g_failures == 0 ? 0 : 1;
}

} // namespace psx::test
