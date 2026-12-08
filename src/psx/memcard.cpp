#include "psx/memcard.h"

#include "core/bits.h"
#include "core/endian.h"
#include "core/fs.h"
#include "core/log.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <kernel.h>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    void Psyz_KernelRaise(unsigned int desc, unsigned int spec);
}

// NOLINTEND(readability-identifier-naming)

namespace
{
constexpr int kPortCount = 2;
constexpr int kMaxOpenFiles = 16;
constexpr int kCardFdBase = 0x1000;

constexpr std::uint32_t kBlockStateInUseFirst = 0x51U;
constexpr std::uint32_t kBlockStateInUseMid = 0x52U;
constexpr std::uint32_t kBlockStateInUseLast = 0x53U;
constexpr std::uint32_t kBlockStateFree = 0xA0U;
constexpr std::uint32_t kBlockStateMask = 0xF0U;
constexpr std::uint32_t kBrokenSectorWord = 0xFFFFFFFFU;
constexpr std::uint16_t kNextBlockEnd = 0xFFFFU;

constexpr std::size_t kBrokenSectorFramesBegin = 16;
constexpr std::size_t kBrokenSectorFramesEnd = 36;
constexpr std::size_t kTestSectorFrame = 63;
constexpr std::size_t kDirSizeOffset = 4;
constexpr std::size_t kDirNextOffset = 8;
constexpr std::size_t kDirNameOffset = 0x0A;
constexpr std::size_t kDirNameCapacity = 20;
constexpr std::size_t kMaxFilenameLen = 19;
constexpr std::size_t kBuPrefixLength = 5;

constexpr int kFlagCreat = 0x0200;
constexpr int kFlagTrunc = 0x0400;
constexpr int kFlagAsync = 0x8000;
constexpr unsigned kBlockCountShift = 16U;
constexpr unsigned kBlockCountMask = 0xFFFFU;

constexpr std::int32_t kChanCardMask = 0x0F;
constexpr unsigned kChanPortShift = 4U;
constexpr std::uint32_t kMaxCardsPerPort = 4U;

constexpr std::uint32_t kHwCard = 0xF0000011U;
constexpr std::uint32_t kSwCard = 0xF4000001U;
constexpr std::uint32_t kEvSpIoe = 0x0004U;
constexpr std::uint32_t kEvSpTimeout = 0x0100U;

struct CardImage
{
    std::array<std::uint8_t, psx::kMemCardSize> data{};
    bool loaded = false;
    bool dirty = false;
};

struct OpenFile
{
    bool in_use = false;
    int port = 0;
    int first_slot = 0;
    std::uint32_t size = 0;
    std::uint32_t offset = 0;
    int flags = 0;
};

struct SearchState
{
    bool active = false;
    int port = 0;
    int next_slot = 0;
    std::string pattern;
};

struct ParsedPath
{
    int port = 0;
    std::string_view name;
};

struct MemCardSystem
{
    std::filesystem::path save_dir;
    std::array<CardImage, kPortCount> cards{};
    std::array<OpenFile, kMaxOpenFiles> files{};
    SearchState search{};
    std::int32_t last_chan = 0;
    psx::MemCardWriteSinkFn write_sink = nullptr;
};

MemCardSystem s_mc;

std::uint8_t* FramePtr(CardImage& card, std::size_t frame)
{
    return card.data.data() + (frame * psx::kMemCardFrameSize);
}

const std::uint8_t* FramePtr(const CardImage& card, std::size_t frame)
{
    return card.data.data() + (frame * psx::kMemCardFrameSize);
}

void UpdateFrameChecksum(std::uint8_t* frame)
{
    const std::span<const std::uint8_t, psx::kMemCardFrameSize> view(frame, psx::kMemCardFrameSize);
    frame[psx::kMemCardFrameSize - 1] = psx::MemCardFrameChecksum(view);
}

bool VerifyHeader(const CardImage& card)
{
    const std::uint8_t* header = FramePtr(card, 0);
    if (header[0] != 'M' || header[1] != 'C')
    {
        return false;
    }
    const std::span<const std::uint8_t, psx::kMemCardFrameSize> view(header,
                                                                     psx::kMemCardFrameSize);
    return header[psx::kMemCardFrameSize - 1] == psx::MemCardFrameChecksum(view);
}

void FormatCardData(CardImage& card)
{
    card.data.fill(0);
    std::uint8_t* header = FramePtr(card, 0);
    header[0] = 'M';
    header[1] = 'C';
    UpdateFrameChecksum(header);

    for (std::size_t slot = 0; slot < psx::kMemCardSlotCount; ++slot)
    {
        std::uint8_t* entry = FramePtr(card, slot + 1);
        core::WriteLe32(entry, kBlockStateFree);
        core::WriteLe16(entry + kDirNextOffset, kNextBlockEnd);
        UpdateFrameChecksum(entry);
    }
    for (std::size_t frame = kBrokenSectorFramesBegin; frame < kBrokenSectorFramesEnd; ++frame)
    {
        std::uint8_t* entry = FramePtr(card, frame);
        core::WriteLe32(entry, kBrokenSectorWord);
        core::WriteLe16(entry + kDirNextOffset, kNextBlockEnd);
        UpdateFrameChecksum(entry);
    }
    std::uint8_t* test_sector = FramePtr(card, kTestSectorFrame);
    std::memcpy(test_sector, header, psx::kMemCardFrameSize);
    card.loaded = true;
}

std::filesystem::path CardPath(int port)
{
    return s_mc.save_dir / (port == 0 ? "card1.mcr" : "card2.mcr");
}

bool PersistCard(int port)
{
    CardImage& card = s_mc.cards[static_cast<std::size_t>(port)];
    if (s_mc.save_dir.empty())
    {
        card.dirty = false;
        return true;
    }
    const std::filesystem::path target = CardPath(port);
    if (s_mc.write_sink != nullptr)
    {
        if (!s_mc.write_sink(target, card.data))
        {
            core::Log::Warn("memcard", "failed to enqueue async write for \"{}\"", target.string());
            return false;
        }
        card.dirty = false;
        return true;
    }
    std::string error;
    if (!core::WriteFileAtomic(target, card.data, &error))
    {
        core::Log::Warn("memcard", "{}", error);
        return false;
    }
    card.dirty = false;
    return true;
}

bool TryLoadCardFromDisk(int port, CardImage& card)
{
    if (s_mc.save_dir.empty())
    {
        return false;
    }
    const std::filesystem::path target = CardPath(port);
    const auto bytes = core::ReadFileBytes(target);
    if (!bytes || bytes->size() != card.data.size())
    {
        return false;
    }
    std::memcpy(card.data.data(), bytes->data(), card.data.size());
    if (!VerifyHeader(card))
    {
        core::Log::Warn("memcard", R"("{}" has an invalid header; using a blank card)",
                        target.string());
        return false;
    }
    card.loaded = true;
    card.dirty = false;
    return true;
}

void EnsureCardLoaded(int port)
{
    CardImage& card = s_mc.cards[static_cast<std::size_t>(port)];
    if (card.loaded || TryLoadCardFromDisk(port, card))
    {
        return;
    }
    FormatCardData(card);
    card.dirty = false;
}

std::optional<ParsedPath> ParseBuPath(std::string_view path, bool allow_no_colon)
{
    int port = -1;
    if (path.starts_with("bu00:"))
    {
        port = 0;
    }
    else if (path.starts_with("bu10:"))
    {
        port = 1;
    }
    else if (allow_no_colon && path == "bu00")
    {
        return ParsedPath{0, {}};
    }
    else if (allow_no_colon && path == "bu10")
    {
        return ParsedPath{1, {}};
    }
    else
    {
        return std::nullopt;
    }
    std::string_view name = path.substr(kBuPrefixLength);
    while (!name.empty() && (name.front() == '/' || name.front() == '\\'))
    {
        name.remove_prefix(1);
    }
    return ParsedPath{port, name};
}

bool WildcardMatch(std::string_view pattern, std::string_view text)
{
    if (pattern.empty())
    {
        return true;
    }
    std::size_t p = 0;
    std::size_t t = 0;
    std::size_t star = std::string_view::npos;
    std::size_t match = 0;
    while (t < text.size())
    {
        if (p < pattern.size() && (pattern[p] == '?' || pattern[p] == text[t]))
        {
            ++p;
            ++t;
        }
        else if (p < pattern.size() && pattern[p] == '*')
        {
            star = p++;
            match = t;
        }
        else if (star != std::string_view::npos)
        {
            p = star + 1;
            t = ++match;
        }
        else
        {
            return false;
        }
    }
    while (p < pattern.size() && pattern[p] == '*')
    {
        ++p;
    }
    return p == pattern.size();
}

bool IsSlotFree(const std::uint8_t* entry)
{
    return (core::ReadLe32(entry) & kBlockStateMask) == kBlockStateFree;
}

std::string_view SlotName(const std::uint8_t* entry)
{
    const auto* raw = reinterpret_cast<const char*>(entry + kDirNameOffset);
    std::size_t len = 0;
    while (len < kDirNameCapacity && raw[len] != '\0')
    {
        ++len;
    }
    return {raw, len};
}

int FindFileSlot(const CardImage& card, std::string_view name)
{
    for (std::size_t slot = 0; slot < psx::kMemCardSlotCount; ++slot)
    {
        const std::uint8_t* entry = FramePtr(card, slot + 1);
        if (core::ReadLe32(entry) == kBlockStateInUseFirst && SlotName(entry) == name)
        {
            return static_cast<int>(slot);
        }
    }
    return -1;
}

std::size_t CollectBlockChain(const CardImage& card, int first_slot,
                              std::array<int, psx::kMemCardSlotCount>& out)
{
    std::size_t count = 0;
    std::uint32_t visited = 0;
    int slot = first_slot;
    while (slot >= 0 && std::cmp_less(slot, psx::kMemCardSlotCount))
    {
        const std::uint32_t bit = 1U << static_cast<unsigned>(slot);
        if ((visited & bit) != 0 || count >= psx::kMemCardSlotCount)
        {
            break;
        }
        visited |= bit;
        out[count++] = slot;
        const std::uint16_t next =
            core::ReadLe16(FramePtr(card, static_cast<std::size_t>(slot) + 1) + kDirNextOffset);
        if (next == kNextBlockEnd)
        {
            break;
        }
        slot = static_cast<int>(next);
    }
    return count;
}

void WriteAllocatedSlot(CardImage& card, int slot_index, std::size_t idx, std::size_t blocks,
                        int next_slot, std::string_view name)
{
    const auto slot = static_cast<std::size_t>(slot_index);
    std::memset(card.data.data() + ((slot + 1) * psx::kMemCardBlockSize), 0,
                psx::kMemCardBlockSize);
    std::uint8_t* entry = FramePtr(card, slot + 1);
    std::memset(entry, 0, psx::kMemCardFrameSize);
    std::uint32_t state = kBlockStateInUseMid;
    if (idx == 0)
    {
        state = kBlockStateInUseFirst;
    }
    else if (idx + 1 == blocks)
    {
        state = kBlockStateInUseLast;
    }
    core::WriteLe32(entry, state);
    if (idx == 0)
    {
        core::WriteLe32(entry + kDirSizeOffset,
                        static_cast<std::uint32_t>(blocks * psx::kMemCardBlockSize));
        const std::size_t name_len = std::min(name.size(), kMaxFilenameLen);
        std::memcpy(entry + kDirNameOffset, name.data(), name_len);
    }
    core::WriteLe16(entry + kDirNextOffset,
                    idx + 1 == blocks ? kNextBlockEnd : static_cast<std::uint16_t>(next_slot));
    UpdateFrameChecksum(entry);
}

int AllocateFile(CardImage& card, std::string_view name, std::size_t blocks)
{
    if (name.empty() || blocks == 0 || blocks > psx::kMemCardSlotCount)
    {
        return -1;
    }
    std::array<int, psx::kMemCardSlotCount> free_slots{};
    std::size_t found = 0;
    for (std::size_t slot = 0; slot < psx::kMemCardSlotCount && found < blocks; ++slot)
    {
        if (IsSlotFree(FramePtr(card, slot + 1)))
        {
            free_slots[found++] = static_cast<int>(slot);
        }
    }
    if (found < blocks)
    {
        return -1;
    }
    for (std::size_t i = 0; i < blocks; ++i)
    {
        const int next = i + 1 < blocks ? free_slots[i + 1] : -1;
        WriteAllocatedSlot(card, free_slots[i], i, blocks, next, name);
    }
    card.dirty = true;
    return free_slots[0];
}

void EraseFile(CardImage& card, int first_slot)
{
    std::array<int, psx::kMemCardSlotCount> chain{};
    const std::size_t count = CollectBlockChain(card, first_slot, chain);
    for (std::size_t i = 0; i < count; ++i)
    {
        std::uint8_t* entry = FramePtr(card, static_cast<std::size_t>(chain[i]) + 1);
        std::memset(entry, 0, psx::kMemCardFrameSize);
        core::WriteLe32(entry, kBlockStateFree);
        core::WriteLe16(entry + kDirNextOffset, kNextBlockEnd);
        UpdateFrameChecksum(entry);
    }
    card.dirty = true;
}

OpenFile* LookupFd(int fd)
{
    const int index = fd - kCardFdBase;
    if (index < 0 || index >= kMaxOpenFiles)
    {
        return nullptr;
    }
    OpenFile& file = s_mc.files[static_cast<std::size_t>(index)];
    return file.in_use ? &file : nullptr;
}

int AllocFdSlot(int port, int first_slot, std::uint32_t size, int flags)
{
    for (int i = 0; i < kMaxOpenFiles; ++i)
    {
        OpenFile& slot = s_mc.files[static_cast<std::size_t>(i)];
        if (!slot.in_use)
        {
            slot = OpenFile{true, port, first_slot, size, 0, flags};
            return kCardFdBase + i;
        }
    }
    return -1;
}

std::size_t TransferFileData(CardImage& card, OpenFile& file, std::uint8_t* buf, std::size_t count,
                             bool is_write)
{
    std::array<int, psx::kMemCardSlotCount> chain{};
    const std::size_t chain_len = CollectBlockChain(card, file.first_slot, chain);
    const std::size_t max_bytes =
        std::min<std::size_t>(file.size, chain_len * psx::kMemCardBlockSize);
    std::size_t done = 0;
    while (done < count && file.offset < max_bytes)
    {
        const std::size_t block_idx = file.offset / psx::kMemCardBlockSize;
        const std::size_t in_block = file.offset % psx::kMemCardBlockSize;
        const std::size_t chunk =
            std::min({count - done, max_bytes - file.offset, psx::kMemCardBlockSize - in_block});
        const std::size_t card_offset =
            ((static_cast<std::size_t>(chain[block_idx]) + 1U) * psx::kMemCardBlockSize) + in_block;
        if (is_write)
        {
            std::memcpy(card.data.data() + card_offset, buf + done, chunk);
        }
        else
        {
            std::memcpy(buf + done, card.data.data() + card_offset, chunk);
        }
        done += chunk;
        file.offset += static_cast<std::uint32_t>(chunk);
    }
    if (is_write && done > 0)
    {
        card.dirty = true;
    }
    return done;
}

bool ValidateChan(std::int32_t chan)
{
    const auto card_no = static_cast<std::uint32_t>(chan & kChanCardMask);
    const auto port_no = static_cast<std::uint32_t>(chan >> kChanPortShift);
    return card_no < kMaxCardsPerPort && port_no < static_cast<std::uint32_t>(kPortCount);
}

std::int32_t RaiseCardOp(std::uint32_t sw_desc, std::int32_t chan)
{
    if (!ValidateChan(chan))
    {
        return 0;
    }
    s_mc.last_chan = chan;
    const std::uint32_t spec = (chan & kChanCardMask) != 0 ? kEvSpTimeout : kEvSpIoe;
    if (sw_desc != 0)
    {
        Psyz_KernelRaise(sw_desc, spec);
    }
    Psyz_KernelRaise(kHwCard, spec);
    return 1;
}

std::int32_t TransferCardSector(std::int32_t chan, std::int32_t block, unsigned char* buf,
                                bool is_write)
{
    if (!ValidateChan(chan) || block < 0 || std::cmp_greater_equal(block, psx::kMemCardFrameCount))
    {
        return 0;
    }
    if ((chan & kChanCardMask) == 0 && buf != nullptr)
    {
        const int port = static_cast<int>(chan >> kChanPortShift);
        EnsureCardLoaded(port);
        CardImage& card = s_mc.cards[static_cast<std::size_t>(port)];
        std::uint8_t* frame = FramePtr(card, static_cast<std::size_t>(block));
        if (is_write)
        {
            std::memcpy(frame, buf, psx::kMemCardFrameSize);
            card.dirty = true;
            PersistCard(port);
        }
        else
        {
            std::memcpy(buf, frame, psx::kMemCardFrameSize);
        }
    }
    return RaiseCardOp(0, chan);
}

bool AdvanceSearch(struct DIRENTRY* out_entry)
{
    if (!s_mc.search.active || out_entry == nullptr)
    {
        return false;
    }
    EnsureCardLoaded(s_mc.search.port);
    const CardImage& card = s_mc.cards[static_cast<std::size_t>(s_mc.search.port)];
    while (std::cmp_less(s_mc.search.next_slot, psx::kMemCardSlotCount))
    {
        const int slot = s_mc.search.next_slot++;
        const std::uint8_t* entry = FramePtr(card, static_cast<std::size_t>(slot) + 1);
        if (core::ReadLe32(entry) != kBlockStateInUseFirst)
        {
            continue;
        }
        const std::string_view name = SlotName(entry);
        if (!WildcardMatch(s_mc.search.pattern, name))
        {
            continue;
        }
        std::memset(out_entry, 0, sizeof(*out_entry));
        const std::size_t copy_len = std::min(name.size(), kMaxFilenameLen);
        std::memcpy(out_entry->name, name.data(), copy_len);
        out_entry->attr = static_cast<int>(kBlockStateInUseFirst);
        out_entry->size = static_cast<int>(core::ReadLe32(entry + kDirSizeOffset));
        return true;
    }
    s_mc.search.active = false;
    return false;
}

int CreateCardFile(CardImage& card, int port, int existing_slot, std::string_view name, int flag)
{
    if (existing_slot >= 0)
    {
        if ((flag & kFlagTrunc) == 0)
        {
            return -1;
        }
        EraseFile(card, existing_slot);
    }
    const auto requested = static_cast<std::size_t>(
        (static_cast<unsigned>(flag) >> kBlockCountShift) & kBlockCountMask);
    const std::size_t blocks = requested == 0 ? 1U : requested;
    const int slot = AllocateFile(card, name, blocks);
    if (slot >= 0)
    {
        PersistCard(port);
    }
    return slot;
}

int OpenCardPath(const char* devname, int flag)
{
    if (devname == nullptr)
    {
        return -1;
    }
    const auto parsed = ParseBuPath(devname, false);
    if (!parsed || parsed->name.empty())
    {
        return -1;
    }
    EnsureCardLoaded(parsed->port);
    CardImage& card = s_mc.cards[static_cast<std::size_t>(parsed->port)];
    const std::string_view name =
        parsed->name.substr(0, std::min(parsed->name.size(), kMaxFilenameLen));
    int slot = FindFileSlot(card, name);
    if ((flag & kFlagCreat) != 0)
    {
        slot = CreateCardFile(card, parsed->port, slot, name, flag);
    }
    if (slot < 0)
    {
        return -1;
    }
    const std::uint32_t size =
        core::ReadLe32(FramePtr(card, static_cast<std::size_t>(slot) + 1) + kDirSizeOffset);
    return AllocFdSlot(parsed->port, slot, size, flag);
}

long TransferCardFd(int fd, void* buf, std::size_t count, bool is_write)
{
    OpenFile* file = LookupFd(fd);
    if (file == nullptr || buf == nullptr)
    {
        return -1;
    }
    EnsureCardLoaded(file->port);
    CardImage& card = s_mc.cards[static_cast<std::size_t>(file->port)];
    const std::size_t transferred =
        TransferFileData(card, *file, static_cast<std::uint8_t*>(buf), count, is_write);
    if (is_write && card.dirty)
    {
        PersistCard(file->port);
    }
    if ((file->flags & kFlagAsync) != 0)
    {
        Psyz_KernelRaise(kSwCard, kEvSpIoe);
    }
    return static_cast<long>(transferred);
}

}

namespace psx
{

std::filesystem::path ResolveSaveDir(const std::filesystem::path& settings_dir, bool headless)
{
    if (const char* env_dir = std::getenv("BOF3_SAVE_DIR");
        env_dir != nullptr && env_dir[0] != '\0')
    {
        return {env_dir};
    }
    if (headless || settings_dir.empty())
    {
        return {};
    }
    return settings_dir / "saves";
}

void ConfigureMemCards(const std::filesystem::path& save_dir)
{
    s_mc.save_dir = save_dir;
    ResetMemCards();
}

void SetMemCardWriteSink(MemCardWriteSinkFn sink)
{
    s_mc.write_sink = sink;
}

void ResetMemCards()
{
    for (OpenFile& file : s_mc.files)
    {
        file = OpenFile{};
    }
    s_mc.search = SearchState{};
    for (CardImage& card : s_mc.cards)
    {
        card.loaded = false;
        card.dirty = false;
    }
    for (int port = 0; port < kPortCount; ++port)
    {
        EnsureCardLoaded(port);
    }
}

std::span<const std::uint8_t> MemCardData(int port)
{
    if (port < 0 || port >= kPortCount)
    {
        return {};
    }
    EnsureCardLoaded(port);
    return s_mc.cards[static_cast<std::size_t>(port)].data;
}

std::uint8_t MemCardFrameChecksum(std::span<const std::uint8_t, kMemCardFrameSize> frame)
{
    return core::XorChecksum(frame.first(kMemCardFrameSize - 1));
}

}

// NOLINTBEGIN(bugprone-reserved-identifier,readability-identifier-naming)
extern "C"
{
    void _bu_init(void)
    {
        for (int port = 0; port < kPortCount; ++port)
        {
            EnsureCardLoaded(port);
        }
    }

    std::int32_t _card_auto(std::int32_t val)
    {
        return val;
    }

    std::int32_t _card_info(std::int32_t chan)
    {
        return RaiseCardOp(kSwCard, chan);
    }

    std::int32_t _card_load(std::int32_t chan)
    {
        return RaiseCardOp(kSwCard, chan);
    }

    void _new_card(void) {}

    std::int32_t _card_status([[maybe_unused]] std::int32_t drv)
    {
        return 1;
    }

    std::int32_t _card_wait([[maybe_unused]] std::int32_t drv)
    {
        return 1;
    }

    std::uint32_t _card_chan(void)
    {
        return static_cast<std::uint32_t>(s_mc.last_chan);
    }

    void InitCARD2([[maybe_unused]] std::int32_t val) {}

    std::int32_t StartCARD2(void)
    {
        return 1;
    }

    std::int32_t StopCARD2(void)
    {
        return 1;
    }

    void _ExitCard(void) {}

    std::int32_t _card_write(std::int32_t chan, std::int32_t block, unsigned char* buf)
    {
        return TransferCardSector(chan, block, buf, true);
    }

    std::int32_t _card_read(std::int32_t chan, std::int32_t block, unsigned char* buf)
    {
        return TransferCardSector(chan, block, buf, false);
    }

    std::int32_t _card_sector_write(std::int32_t chan, std::int32_t block, unsigned char* buf)
    {
        if (buf == nullptr)
        {
            return 0;
        }
        UpdateFrameChecksum(buf);
        if (_card_write(chan, block, buf) != 1)
        {
            return 0;
        }
        std::array<unsigned char, psx::kMemCardFrameSize> verify{};
        if (_card_read(chan, block, verify.data()) != 1)
        {
            return 0;
        }
        return buf[psx::kMemCardFrameSize - 1] == psx::MemCardFrameChecksum(verify) ? 1 : 0;
    }

    struct DIRENTRY* my_firstfile(const char* dir_path, struct DIRENTRY* first_entry)
    {
        if (dir_path == nullptr || first_entry == nullptr)
        {
            return nullptr;
        }
        const auto parsed = ParseBuPath(dir_path, true);
        if (!parsed)
        {
            return nullptr;
        }
        s_mc.search = SearchState{true, parsed->port, 0, std::string(parsed->name)};
        return AdvanceSearch(first_entry) ? first_entry : nullptr;
    }

    struct DIRENTRY* my_nextfile(struct DIRENTRY* out_entry)
    {
        return AdvanceSearch(out_entry) ? out_entry : nullptr;
    }

    std::int32_t my_erase(const char* path)
    {
        if (path == nullptr)
        {
            return 0;
        }
        const auto parsed = ParseBuPath(path, false);
        if (!parsed || parsed->name.empty())
        {
            return 0;
        }
        EnsureCardLoaded(parsed->port);
        CardImage& card = s_mc.cards[static_cast<std::size_t>(parsed->port)];
        const int slot = FindFileSlot(card, parsed->name);
        if (slot < 0)
        {
            return 0;
        }
        EraseFile(card, slot);
        PersistCard(parsed->port);
        return 1;
    }

    std::int32_t my_format(const char* fs)
    {
        if (fs == nullptr)
        {
            return 0;
        }
        const auto parsed = ParseBuPath(fs, true);
        if (!parsed)
        {
            return 0;
        }
        CardImage& card = s_mc.cards[static_cast<std::size_t>(parsed->port)];
        FormatCardData(card);
        card.dirty = true;
        PersistCard(parsed->port);
        return 1;
    }

#ifdef _WIN32
    int psyz_open(const char* devname, int flag, ...)
    {
        return OpenCardPath(devname, flag);
    }

    int psyz_read(int fd, void* buf, unsigned int n)
    {
        return static_cast<int>(TransferCardFd(fd, buf, n, false));
    }

    int psyz_write(int fd, const void* buf, unsigned int n)
    {
        return static_cast<int>(TransferCardFd(fd, const_cast<void*>(buf), n, true));
    }
#else
    int psyz_open(const char* devname, int flag)
    {
        return OpenCardPath(devname, flag);
    }

    long psyz_read(long fd, void* buf, long n)
    {
        if (n < 0)
        {
            return -1;
        }
        return TransferCardFd(static_cast<int>(fd), buf, static_cast<std::size_t>(n), false);
    }

    int psyz_write(int fd, char* buf, int n)
    {
        if (n < 0)
        {
            return -1;
        }
        return static_cast<int>(TransferCardFd(fd, buf, static_cast<std::size_t>(n), true));
    }
#endif

    int psyz_close(int fd)
    {
        OpenFile* file = LookupFd(fd);
        if (file == nullptr)
        {
            return -1;
        }
        if (s_mc.cards[static_cast<std::size_t>(file->port)].dirty)
        {
            PersistCard(file->port);
        }
        *file = OpenFile{};
        return 0;
    }

    unsigned long psyz_lseek(int fd, unsigned int offset, int flag)
    {
        OpenFile* file = LookupFd(fd);
        if (file == nullptr)
        {
            return static_cast<unsigned long>(-1);
        }
        std::int64_t target = 0;
        const auto signed_offset = static_cast<std::int32_t>(offset);
        if (flag == SEEK_SET)
        {
            target = static_cast<std::int64_t>(offset);
        }
        else if (flag == SEEK_CUR)
        {
            target = static_cast<std::int64_t>(file->offset) + signed_offset;
        }
        else if (flag == SEEK_END)
        {
            target = static_cast<std::int64_t>(file->size) + signed_offset;
        }
        else
        {
            return static_cast<unsigned long>(-1);
        }
        if (target < 0 || std::cmp_greater(target, file->size))
        {
            return static_cast<unsigned long>(-1);
        }
        file->offset = static_cast<std::uint32_t>(target);
        return file->offset;
    }

    long psyz_ioctl([[maybe_unused]] int fd, [[maybe_unused]] int com, [[maybe_unused]] int arg)
    {
        return -1;
    }
}
// NOLINTEND(bugprone-reserved-identifier,readability-identifier-naming)
