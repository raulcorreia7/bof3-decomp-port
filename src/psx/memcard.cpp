#include "psx/memcard.h"

#include "psx/console.h"
#include "psx/kernel.h"
#include "psx/psyq/_abi.h"
#include "psx/psyq/_backend.h"
#include "psx/psyq/kernel.h"
#include "psx/vsync.h"

#include "core/bits.h"
#include "core/endian.h"
#include "core/fs.h"
#include "core/log.h"
#include "platform/platform.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    void PsxBackend_KernelRaise(unsigned int desc, unsigned int spec);
}

// NOLINTEND(readability-identifier-naming)

namespace psx
{
namespace
{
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

struct ParsedPath
{
    int port = 0;
    std::string_view name;
};

std::uint8_t* FramePtr(std::array<std::uint8_t, kMemCardSize>& data, std::size_t frame)
{
    return data.data() + (frame * kMemCardFrameSize);
}

const std::uint8_t* FramePtr(const std::array<std::uint8_t, kMemCardSize>& data, std::size_t frame)
{
    return data.data() + (frame * kMemCardFrameSize);
}

void UpdateFrameChecksum(std::uint8_t* frame)
{
    const std::span<const std::uint8_t, kMemCardFrameSize> view(frame, kMemCardFrameSize);
    frame[kMemCardFrameSize - 1] = MemCardFrameChecksum(view);
}

bool VerifyHeader(const std::array<std::uint8_t, kMemCardSize>& data)
{
    const std::uint8_t* header = FramePtr(data, 0);
    if (header[0] != 'M' || header[1] != 'C')
    {
        return false;
    }
    const std::span<const std::uint8_t, kMemCardFrameSize> view(header, kMemCardFrameSize);
    return header[kMemCardFrameSize - 1] == MemCardFrameChecksum(view);
}

void FormatCardData(std::span<std::uint8_t, kMemCardSize> data)
{
    std::ranges::fill(data, std::uint8_t{0});
    auto frame_ptr = [&](std::size_t frame) { return data.data() + (frame * kMemCardFrameSize); };
    std::uint8_t* header = frame_ptr(0);
    header[0] = 'M';
    header[1] = 'C';
    UpdateFrameChecksum(header);

    for (std::size_t slot = 0; slot < kMemCardSlotCount; ++slot)
    {
        std::uint8_t* entry = frame_ptr(slot + 1);
        core::WriteLe32(entry, kBlockStateFree);
        core::WriteLe16(entry + kDirNextOffset, kNextBlockEnd);
        UpdateFrameChecksum(entry);
    }
    for (std::size_t frame = kBrokenSectorFramesBegin; frame < kBrokenSectorFramesEnd; ++frame)
    {
        std::uint8_t* entry = frame_ptr(frame);
        core::WriteLe32(entry, kBrokenSectorWord);
        core::WriteLe16(entry + kDirNextOffset, kNextBlockEnd);
        UpdateFrameChecksum(entry);
    }
    std::uint8_t* test_sector = frame_ptr(kTestSectorFrame);
    std::memcpy(test_sector, header, kMemCardFrameSize);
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

int FindFileSlot(const std::array<std::uint8_t, kMemCardSize>& data, std::string_view name)
{
    for (std::size_t slot = 0; slot < kMemCardSlotCount; ++slot)
    {
        const std::uint8_t* entry = FramePtr(data, slot + 1);
        if (core::ReadLe32(entry) == kBlockStateInUseFirst && SlotName(entry) == name)
        {
            return static_cast<int>(slot);
        }
    }
    return -1;
}

std::size_t CollectBlockChain(const std::array<std::uint8_t, kMemCardSize>& data, int first_slot,
                              std::array<int, kMemCardSlotCount>& out)
{
    std::size_t count = 0;
    std::uint32_t visited = 0;
    int slot = first_slot;
    while (slot >= 0 && std::cmp_less(slot, kMemCardSlotCount))
    {
        const std::uint32_t bit = 1U << static_cast<unsigned>(slot);
        if ((visited & bit) != 0 || count >= kMemCardSlotCount)
        {
            break;
        }
        visited |= bit;
        out[count++] = slot;
        const std::uint16_t next =
            core::ReadLe16(FramePtr(data, static_cast<std::size_t>(slot) + 1) + kDirNextOffset);
        if (next == kNextBlockEnd)
        {
            break;
        }
        slot = static_cast<int>(next);
    }
    return count;
}

void WriteAllocatedSlot(std::array<std::uint8_t, kMemCardSize>& data, int slot_index,
                        std::size_t idx, std::size_t blocks, int next_slot, std::string_view name)
{
    const auto slot = static_cast<std::size_t>(slot_index);
    std::memset(data.data() + ((slot + 1) * kMemCardBlockSize), 0, kMemCardBlockSize);
    std::uint8_t* entry = FramePtr(data, slot + 1);
    std::memset(entry, 0, kMemCardFrameSize);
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
                        static_cast<std::uint32_t>(blocks * kMemCardBlockSize));
        const std::size_t name_len = std::min(name.size(), kMaxFilenameLen);
        std::memcpy(entry + kDirNameOffset, name.data(), name_len);
    }
    core::WriteLe16(entry + kDirNextOffset,
                    idx + 1 == blocks ? kNextBlockEnd : static_cast<std::uint16_t>(next_slot));
    UpdateFrameChecksum(entry);
}

int AllocateFile(std::array<std::uint8_t, kMemCardSize>& data, bool& dirty, std::string_view name,
                 std::size_t blocks)
{
    if (name.empty() || blocks == 0 || blocks > kMemCardSlotCount)
    {
        return -1;
    }
    std::array<int, kMemCardSlotCount> free_slots{};
    std::size_t found = 0;
    for (std::size_t slot = 0; slot < kMemCardSlotCount && found < blocks; ++slot)
    {
        if (IsSlotFree(FramePtr(data, slot + 1)))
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
        WriteAllocatedSlot(data, free_slots[i], i, blocks, next, name);
    }
    dirty = true;
    return free_slots[0];
}

std::size_t EraseFile(std::array<std::uint8_t, kMemCardSize>& data, bool& dirty, int first_slot)
{
    std::array<int, kMemCardSlotCount> chain{};
    const std::size_t count = CollectBlockChain(data, first_slot, chain);
    for (std::size_t i = 0; i < count; ++i)
    {
        std::uint8_t* entry = FramePtr(data, static_cast<std::size_t>(chain[i]) + 1);
        std::memset(entry, 0, kMemCardFrameSize);
        core::WriteLe32(entry, kBlockStateFree);
        core::WriteLe16(entry + kDirNextOffset, kNextBlockEnd);
        UpdateFrameChecksum(entry);
    }
    dirty = true;
    return count;
}

bool ValidateChan(std::int32_t chan)
{
    const auto card_no = static_cast<std::uint32_t>(chan & kChanCardMask);
    const auto port_no = static_cast<std::uint32_t>(chan >> kChanPortShift);
    return card_no < kMaxCardsPerPort &&
           port_no < static_cast<std::uint32_t>(MemoryCards::kPortCount);
}

void CopyDirEntry(const MemCardDirEntry& src, struct DIRENTRY& dst)
{
    std::memset(&dst, 0, sizeof(dst));
    std::memcpy(dst.name, src.name.data(), std::min(sizeof(dst.name), src.name.size()));
    dst.attr = src.attr;
    dst.size = src.size;
}

} // namespace

void CDiskCardStore::SetCardName(int port, std::string_view name)
{
    if (port < 0 || port >= kMemCardPortCount)
    {
        return;
    }
    const std::filesystem::path leaf = std::filesystem::path(name).filename();
    const std::string fallback = port == 0 ? "card1.mcr" : "card2.mcr";
    m_card_names[static_cast<std::size_t>(port)] = leaf.empty() ? fallback : leaf.generic_string();
    m_card_paths[static_cast<std::size_t>(port)].clear();
}

void CDiskCardStore::SetCardPath(int port, std::filesystem::path path)
{
    if (port >= 0 && port < kMemCardPortCount)
    {
        m_card_paths[static_cast<std::size_t>(port)] = std::move(path);
    }
}

std::filesystem::path CDiskCardStore::CardPath(int port) const
{
    const auto idx = static_cast<std::size_t>(port == 0 ? 0 : 1);
    if (!m_card_paths[idx].empty())
    {
        return m_card_paths[idx].is_absolute() || m_save_dir.empty()
                   ? m_card_paths[idx]
                   : m_save_dir / m_card_paths[idx];
    }
    return m_save_dir / m_card_names[idx];
}

void CDiskCardStore::EnsureReady()
{
    std::error_code ec;
    const auto mkdir = [&](const std::filesystem::path& dir)
    {
        if (!dir.empty())
        {
            std::filesystem::create_directories(dir, ec);
            if (ec)
            {
                core::Log::Warn("memcard", R"(cannot create save directory "{}": {})", dir.string(),
                                ec.message());
            }
        }
    };
    mkdir(m_save_dir);
    for (int port = 0; port < kMemCardPortCount; ++port)
    {
        if (!m_card_paths[static_cast<std::size_t>(port)].empty())
        {
            mkdir(CardPath(port).parent_path());
        }
    }
}

CardReadStatus CDiskCardStore::Read(int port, std::vector<std::uint8_t>& out)
{
    const std::filesystem::path target = CardPath(port);
    if (target.empty())
    {
        return CardReadStatus::Missing;
    }
    std::error_code ec;
    if (!std::filesystem::exists(target, ec))
    {
        return CardReadStatus::Missing;
    }
    const auto bytes = core::ReadFileBytes(target);
    if (!bytes)
    {
        core::Log::Warn("memcard", R"(cannot read "{}"; using a blank card)", target.string());
        return CardReadStatus::Error;
    }
    out = *bytes;
    return CardReadStatus::Ok;
}

bool CDiskCardStore::Write(int port, std::span<const std::uint8_t> data)
{
    const std::filesystem::path target = CardPath(port);
    if (target.empty())
    {
        return true;
    }
    std::string error;
    if (!core::WriteFileAtomic(target, data, &error))
    {
        core::Log::Warn("memcard", "{}", error);
        return false;
    }
    return true;
}

CardReadStatus CMemoryCardStore::Read(int port, std::vector<std::uint8_t>& out)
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

bool CMemoryCardStore::Write(int port, std::span<const std::uint8_t> data)
{
    if (port < 0 || port >= kMemCardPortCount)
    {
        return false;
    }
    const auto idx = static_cast<std::size_t>(port);
    m_cards[idx] = std::vector<std::uint8_t>(data.begin(), data.end());
    ++m_write_counts[idx];
    return true;
}

void CMemoryCardStore::SetRaw(int port, std::vector<std::uint8_t> bytes)
{
    if (port >= 0 && port < kMemCardPortCount)
    {
        m_cards[static_cast<std::size_t>(port)] = std::move(bytes);
    }
}

const std::optional<std::vector<std::uint8_t>>& CMemoryCardStore::Raw(int port) const noexcept
{
    static const std::optional<std::vector<std::uint8_t>> s_empty;
    if (port < 0 || port >= kMemCardPortCount)
    {
        return s_empty;
    }
    return m_cards[static_cast<std::size_t>(port)];
}

int CMemoryCardStore::WriteCount(int port) const noexcept
{
    if (port < 0 || port >= kMemCardPortCount)
    {
        return 0;
    }
    return m_write_counts[static_cast<std::size_t>(port)];
}

bool MemoryCards::PersistCard(int port)
{
    CardImage& card = m_cards[static_cast<std::size_t>(port)];
    if (m_store == nullptr)
    {
        card.dirty = false;
        return true;
    }
    if (!m_store->Write(port, card.data))
    {
        return false;
    }
    card.dirty = false;
    return true;
}

bool MemoryCards::TryLoadCardFromStore(int port, CardImage& card, bool& card_exists) const
{
    card_exists = false;
    if (m_store == nullptr)
    {
        return false;
    }
    std::vector<std::uint8_t> bytes;
    const CardReadStatus status = m_store->Read(port, bytes);
    if (status == CardReadStatus::Missing)
    {
        return false;
    }
    card_exists = true;
    if (status != CardReadStatus::Ok)
    {
        return false;
    }
    if (bytes.size() != card.data.size())
    {
        core::Log::Warn("memcard",
                        "card {} has unexpected size {} (expected {}); using a blank card",
                        port + 1, bytes.size(), card.data.size());
        return false;
    }
    std::memcpy(card.data.data(), bytes.data(), card.data.size());
    if (!VerifyHeader(card.data))
    {
        core::Log::Warn("memcard", "card {} has an invalid header; using a blank card", port + 1);
        return false;
    }
    card.loaded = true;
    card.dirty = false;
    return true;
}

void MemoryCards::EnsureCardLoaded(int port)
{
    CardImage& card = m_cards[static_cast<std::size_t>(port)];
    if (card.loaded)
    {
        return;
    }
    bool card_exists = false;
    if (TryLoadCardFromStore(port, card, card_exists))
    {
        return;
    }
    FormatCardData(card.data);
    card.loaded = true;
    card.dirty = false;
    if (m_store != nullptr && !card_exists)
    {
        (void)PersistCard(port);
    }
}

MemoryCards::OpenFile* MemoryCards::LookupFd(int fd)
{
    const int index = fd - kCardFdBase;
    if (index < 0 || index >= kMaxOpenFiles)
    {
        return nullptr;
    }
    OpenFile& file = m_files[static_cast<std::size_t>(index)];
    return file.in_use ? &file : nullptr;
}

int MemoryCards::AllocFdSlot(int port, int first_slot, std::uint32_t size, int flags)
{
    for (int i = 0; i < kMaxOpenFiles; ++i)
    {
        OpenFile& slot = m_files[static_cast<std::size_t>(i)];
        if (!slot.in_use)
        {
            slot = OpenFile{true, port, first_slot, size, 0, flags};
            return kCardFdBase + i;
        }
    }
    return -1;
}

void MemoryCards::RaiseEvent(std::uint32_t desc, std::uint32_t spec) const
{
    if (m_event_sink != nullptr)
    {
        m_event_sink->Raise(desc, spec);
    }
    else
    {
        PsxBackend_KernelRaise(desc, spec);
    }
}

void MemoryCards::PaceVBlanks(int vblanks)
{
    if (vblanks <= 0)
    {
        return;
    }
    m_paced_vblanks += static_cast<std::uint64_t>(vblanks);
    if (!IsInGameFiber())
    {
        return;
    }
    EventKernel& events = ActiveConsole()->events;
    for (int i = 0; i < vblanks; ++i)
    {
        events.SetPendingVBlanks(1);
        events.SetLastYieldMode(0);
        YieldAtVSync();
    }
}

std::int32_t MemoryCards::RaiseCardOp(std::uint32_t sw_desc, std::int32_t chan, int vblanks)
{
    if (!ValidateChan(chan))
    {
        return 0;
    }
    m_last_chan = chan;
    PaceVBlanks(vblanks);
    const std::uint32_t spec = (chan & kChanCardMask) != 0 ? EvSpTIMOUT : EvSpIOE;
    if (sw_desc != 0)
    {
        RaiseEvent(sw_desc, spec);
    }
    RaiseEvent(HwCARD, spec);
    return 1;
}

std::int32_t MemoryCards::TransferCardSector(std::int32_t chan, std::int32_t block,
                                             std::uint8_t* buf, bool is_write)
{
    if (!ValidateChan(chan) || block < 0 || std::cmp_greater_equal(block, kMemCardFrameCount))
    {
        return 0;
    }
    if ((chan & kChanCardMask) == 0 && buf != nullptr)
    {
        const int port = static_cast<int>(chan >> kChanPortShift);
        EnsureCardLoaded(port);
        CardImage& card = m_cards[static_cast<std::size_t>(port)];
        std::uint8_t* frame = FramePtr(card.data, static_cast<std::size_t>(block));
        if (is_write)
        {
            std::memcpy(frame, buf, kMemCardFrameSize);
            card.dirty = true;
            PersistCard(port);
        }
        else
        {
            std::memcpy(buf, frame, kMemCardFrameSize);
        }
    }
    const int vblanks = is_write ? kMemCardWriteFrameVBlanks : kMemCardReadFrameVBlanks;
    return RaiseCardOp(0, chan, vblanks);
}

bool MemoryCards::AdvanceSearch(MemCardDirEntry& out_entry)
{
    if (!m_search.active)
    {
        return false;
    }
    EnsureCardLoaded(m_search.port);
    const CardImage& card = m_cards[static_cast<std::size_t>(m_search.port)];
    while (std::cmp_less(m_search.next_slot, kMemCardSlotCount))
    {
        const int slot = m_search.next_slot++;
        const std::uint8_t* entry = FramePtr(card.data, static_cast<std::size_t>(slot) + 1);
        if (core::ReadLe32(entry) != kBlockStateInUseFirst)
        {
            continue;
        }
        const std::string_view name = SlotName(entry);
        if (!WildcardMatch(m_search.pattern, name))
        {
            continue;
        }
        out_entry = MemCardDirEntry{};
        const std::size_t copy_len = std::min(name.size(), kMaxFilenameLen);
        std::memcpy(out_entry.name.data(), name.data(), copy_len);
        out_entry.attr = static_cast<std::int32_t>(kBlockStateInUseFirst);
        out_entry.size = static_cast<std::int32_t>(core::ReadLe32(entry + kDirSizeOffset));
        return true;
    }
    m_search.active = false;
    return false;
}

int MemoryCards::CreateCardFile(CardImage& card, int port, int existing_slot, std::string_view name,
                                int flag)
{
    std::size_t dir_writes = 0;
    if (existing_slot >= 0)
    {
        if ((flag & kFlagTrunc) == 0)
        {
            return -1;
        }
        dir_writes += EraseFile(card.data, card.dirty, existing_slot);
    }
    const auto requested = static_cast<std::size_t>(
        (static_cast<unsigned>(flag) >> kBlockCountShift) & kBlockCountMask);
    const std::size_t blocks = requested == 0 ? 1U : requested;
    const int slot = AllocateFile(card.data, card.dirty, name, blocks);
    if (slot >= 0)
    {
        dir_writes += blocks;
        PersistCard(port);
    }
    PaceVBlanks(static_cast<int>(dir_writes) * kMemCardWriteFrameVBlanks);
    return slot;
}

std::int32_t MemoryCards::TransferCardFd(int fd, void* buf, std::size_t count, bool is_write)
{
    OpenFile* file = LookupFd(fd);
    if (file == nullptr || buf == nullptr)
    {
        return -1;
    }
    EnsureCardLoaded(file->port);
    CardImage& card = m_cards[static_cast<std::size_t>(file->port)];
    std::array<int, kMemCardSlotCount> chain{};
    const std::size_t chain_len = CollectBlockChain(card.data, file->first_slot, chain);
    const std::size_t max_bytes = std::min<std::size_t>(file->size, chain_len * kMemCardBlockSize);
    auto* bytes_buf = static_cast<std::uint8_t*>(buf);
    std::size_t done = 0;
    while (done < count && file->offset < max_bytes)
    {
        const std::size_t block_idx = file->offset / kMemCardBlockSize;
        const std::size_t in_block = file->offset % kMemCardBlockSize;
        const std::size_t chunk =
            std::min({count - done, max_bytes - file->offset, kMemCardBlockSize - in_block});
        const std::size_t card_offset =
            ((static_cast<std::size_t>(chain[block_idx]) + 1U) * kMemCardBlockSize) + in_block;
        if (is_write)
        {
            std::memcpy(card.data.data() + card_offset, bytes_buf + done, chunk);
        }
        else
        {
            std::memcpy(bytes_buf + done, card.data.data() + card_offset, chunk);
        }
        done += chunk;
        file->offset += static_cast<std::uint32_t>(chunk);
    }
    if (is_write && done > 0)
    {
        card.dirty = true;
        PersistCard(file->port);
    }
    const std::size_t frames = (done + kMemCardFrameSize - 1U) / kMemCardFrameSize;
    const int per_frame = is_write ? kMemCardWriteFrameVBlanks : kMemCardReadFrameVBlanks;
    PaceVBlanks(static_cast<int>(frames) * per_frame);
    if ((file->flags & kFlagAsync) != 0)
    {
        RaiseEvent(SwCARD, EvSpIOE);
    }
    return static_cast<std::int32_t>(done);
}

void MemoryCards::Configure(const std::filesystem::path& save_dir)
{
    m_disk_store.SetSaveDir(save_dir);
    SetStore(m_disk_store.Active() ? static_cast<ICardStore*>(&m_disk_store) : nullptr);
}

void MemoryCards::SetStore(ICardStore* store)
{
    m_store = store;
    if (m_store != nullptr)
    {
        m_store->EnsureReady();
    }
    Reset();
}

void MemoryCards::SetCardName(int port, std::string_view name)
{
    m_disk_store.SetCardName(port, name);
    ReloadCard(port);
}

void MemoryCards::SetCardPath(int port, const std::filesystem::path& path)
{
    m_disk_store.SetCardPath(port, path);
    if (m_store == nullptr && m_disk_store.Active())
    {
        m_store = &m_disk_store;
    }
    if (m_store == &m_disk_store)
    {
        m_disk_store.EnsureReady();
    }
    ReloadCard(port);
}

void MemoryCards::ReloadCard(int port)
{
    if (port < 0 || port >= kPortCount)
    {
        return;
    }
    for (OpenFile& file : m_files)
    {
        if (file.in_use && file.port == port)
        {
            file = OpenFile{};
        }
    }
    CardImage& card = m_cards[static_cast<std::size_t>(port)];
    card.loaded = false;
    card.dirty = false;
    EnsureCardLoaded(port);
}

void MemoryCards::Reset()
{
    for (OpenFile& file : m_files)
    {
        file = OpenFile{};
    }
    m_search = SearchState{};
    for (CardImage& card : m_cards)
    {
        card.loaded = false;
        card.dirty = false;
    }
    for (int port = 0; port < kPortCount; ++port)
    {
        EnsureCardLoaded(port);
    }
}

void MemoryCards::BuInit()
{
    for (int port = 0; port < kPortCount; ++port)
    {
        EnsureCardLoaded(port);
    }
}

std::span<const std::uint8_t> MemoryCards::Data(int port)
{
    if (port < 0 || port >= kPortCount)
    {
        return {};
    }
    EnsureCardLoaded(port);
    return m_cards[static_cast<std::size_t>(port)].data;
}

std::int32_t MemoryCards::CardInfo(std::int32_t chan)
{
    return RaiseCardOp(SwCARD, chan, kMemCardInfoVBlanks);
}

std::int32_t MemoryCards::CardLoad(std::int32_t chan)
{
    const int vblanks = (chan & kChanCardMask) == 0
                            ? (kMemCardLoadFrames * kMemCardReadFrameVBlanks)
                            : kMemCardInfoVBlanks;
    return RaiseCardOp(SwCARD, chan, vblanks);
}

std::int32_t MemoryCards::ReadSector(std::int32_t chan, std::int32_t block, std::uint8_t* buf)
{
    return TransferCardSector(chan, block, buf, false);
}

std::int32_t MemoryCards::WriteSector(std::int32_t chan, std::int32_t block,
                                      const std::uint8_t* buf)
{
    return TransferCardSector(chan, block, const_cast<std::uint8_t*>(buf), true);
}

std::int32_t MemoryCards::WriteSectorVerified(std::int32_t chan, std::int32_t block,
                                              std::uint8_t* buf)
{
    if (buf == nullptr)
    {
        return 0;
    }
    UpdateFrameChecksum(buf);
    if (WriteSector(chan, block, buf) != 1)
    {
        return 0;
    }
    std::array<std::uint8_t, kMemCardFrameSize> verify{};
    if (ReadSector(chan, block, verify.data()) != 1)
    {
        return 0;
    }
    return buf[kMemCardFrameSize - 1] == MemCardFrameChecksum(verify) ? 1 : 0;
}

bool MemoryCards::FirstFile(const char* dir_path, MemCardDirEntry& out_entry)
{
    if (dir_path == nullptr)
    {
        return false;
    }
    const auto parsed = ParseBuPath(dir_path, true);
    if (!parsed)
    {
        return false;
    }
    m_search = SearchState{true, parsed->port, 0, std::string(parsed->name)};
    return AdvanceSearch(out_entry);
}

bool MemoryCards::NextFile(MemCardDirEntry& out_entry)
{
    return AdvanceSearch(out_entry);
}

std::int32_t MemoryCards::Erase(const char* path)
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
    CardImage& card = m_cards[static_cast<std::size_t>(parsed->port)];
    const int slot = FindFileSlot(card.data, parsed->name);
    if (slot < 0)
    {
        return 0;
    }
    const std::size_t freed = EraseFile(card.data, card.dirty, slot);
    PersistCard(parsed->port);
    PaceVBlanks(static_cast<int>(freed) * kMemCardWriteFrameVBlanks);
    return 1;
}

std::int32_t MemoryCards::Format(const char* fs)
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
    CardImage& card = m_cards[static_cast<std::size_t>(parsed->port)];
    FormatCardData(card.data);
    card.loaded = true;
    card.dirty = true;
    PersistCard(parsed->port);
    PaceVBlanks(kMemCardFormatFrames * kMemCardWriteFrameVBlanks);
    return 1;
}

int MemoryCards::Open(const char* devname, int flag)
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
    CardImage& card = m_cards[static_cast<std::size_t>(parsed->port)];
    const std::string_view name =
        parsed->name.substr(0, std::min(parsed->name.size(), kMaxFilenameLen));
    int slot = FindFileSlot(card.data, name);
    if ((flag & kFlagCreat) != 0)
    {
        slot = CreateCardFile(card, parsed->port, slot, name, flag);
    }
    if (slot < 0)
    {
        return -1;
    }
    const std::uint32_t size =
        core::ReadLe32(FramePtr(card.data, static_cast<std::size_t>(slot) + 1) + kDirSizeOffset);
    return AllocFdSlot(parsed->port, slot, size, flag);
}

std::int32_t MemoryCards::Read(int fd, void* buf, std::size_t count)
{
    return TransferCardFd(fd, buf, count, false);
}

std::int32_t MemoryCards::Write(int fd, const void* buf, std::size_t count)
{
    return TransferCardFd(fd, const_cast<void*>(buf), count, true);
}

int MemoryCards::Close(int fd)
{
    OpenFile* file = LookupFd(fd);
    if (file == nullptr)
    {
        return -1;
    }
    if (m_cards[static_cast<std::size_t>(file->port)].dirty)
    {
        PersistCard(file->port);
    }
    *file = OpenFile{};
    return 0;
}

std::uint32_t MemoryCards::Lseek(int fd, std::uint32_t offset, int flag)
{
    constexpr std::uint32_t kSeekError = ~std::uint32_t{0U};
    OpenFile* file = LookupFd(fd);
    if (file == nullptr)
    {
        return kSeekError;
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
        return kSeekError;
    }
    if (target < 0 || std::cmp_greater(target, file->size))
    {
        return kSeekError;
    }
    file->offset = static_cast<std::uint32_t>(target);
    return file->offset;
}

bool MemoryCards::CaptureSnapshot(std::vector<std::uint8_t>& out)
{
    for (int port = 0; port < kPortCount; ++port)
    {
        EnsureCardLoaded(port);
    }
    const std::size_t total = static_cast<std::size_t>(kPortCount) * kMemCardSize;
    out.clear();
    out.resize(total);
    for (int port = 0; port < kPortCount; ++port)
    {
        const auto& card = m_cards[static_cast<std::size_t>(port)];
        std::memcpy(out.data() + (static_cast<std::size_t>(port) * kMemCardSize), card.data.data(),
                    kMemCardSize);
    }
    return true;
}

bool MemoryCards::RestoreSnapshot(std::span<const std::uint8_t> data)
{
    const std::size_t total = static_cast<std::size_t>(kPortCount) * kMemCardSize;
    if (data.size() != total)
    {
        return false;
    }
    for (OpenFile& file : m_files)
    {
        file = OpenFile{};
    }
    m_search = SearchState{};
    for (int port = 0; port < kPortCount; ++port)
    {
        auto& card = m_cards[static_cast<std::size_t>(port)];
        std::memcpy(card.data.data(), data.data() + (static_cast<std::size_t>(port) * kMemCardSize),
                    kMemCardSize);
        card.loaded = true;
        card.dirty = false;
    }
    return true;
}

std::filesystem::path ResolveSaveDir(const std::filesystem::path& settings_dir, bool headless)
{
    if (const char* env_dir = core::GetEnv("BOF3_SAVE_DIR");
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
    ActiveConsole()->memcards.Configure(save_dir);
}

void SetMemCardStore(ICardStore* store)
{
    if (store == nullptr && !HasActiveConsole())
    {
        return;
    }
    ActiveConsole()->memcards.SetStore(store);
}

void SetMemCardName(int port, std::string_view name)
{
    if (!HasActiveConsole())
    {
        return;
    }
    ActiveConsole()->memcards.SetCardName(port, name);
}

void SetMemCardPath(int port, const std::filesystem::path& path)
{
    ActiveConsole()->memcards.SetCardPath(port, path);
}

void ReloadMemCard(int port)
{
    if (!HasActiveConsole())
    {
        return;
    }
    ActiveConsole()->memcards.ReloadCard(port);
}

void SetMemCardEventSink(IEventSink* sink)
{
    ActiveConsole()->memcards.SetEventSink(sink);
}

void ResetMemCards()
{
    ActiveConsole()->memcards.Reset();
}

std::span<const std::uint8_t> MemCardData(int port)
{
    return ActiveConsole()->memcards.Data(port);
}

std::uint64_t MemCardPacedVBlanks() noexcept
{
    return ActiveConsole()->memcards.PacedVBlanks();
}

void ResetMemCardPacedVBlanks() noexcept
{
    ActiveConsole()->memcards.ResetPacedVBlanks();
}

std::uint8_t MemCardFrameChecksum(std::span<const std::uint8_t, kMemCardFrameSize> frame)
{
    return core::XorChecksum(frame.first(kMemCardFrameSize - 1));
}

bool IsMemCardImage(std::span<const std::uint8_t> card) noexcept
{
    return card.size() == kMemCardSize && card[0] == 'M' && card[1] == 'C';
}

void FormatBlankMemCard(std::vector<std::uint8_t>& card)
{
    card.assign(kMemCardSize, 0U);
    FormatCardData(std::span<std::uint8_t, kMemCardSize>(card.data(), kMemCardSize));
}

bool IsMemCardSlotOccupied(std::span<const std::uint8_t> card, int slot) noexcept
{
    if (card.size() != kMemCardSize || slot < 1 || std::cmp_greater(slot, kMemCardSlotCount))
    {
        return false;
    }
    const std::size_t off = static_cast<std::size_t>(slot) * kMemCardFrameSize;
    return card[off] == kBlockStateInUseFirst;
}

std::string ReadMemCardSlotFilename(std::span<const std::uint8_t> card, int slot)
{
    if (card.size() != kMemCardSize || slot < 1 || std::cmp_greater(slot, kMemCardSlotCount))
    {
        return {};
    }
    const std::size_t off = (static_cast<std::size_t>(slot) * kMemCardFrameSize) + kDirNameOffset;
    std::string name;
    for (std::size_t i = 0; i < kDirNameCapacity; ++i)
    {
        const char ch = static_cast<char>(card[off + i]);
        if (ch == '\0')
        {
            break;
        }
        name.push_back(ch);
    }
    return name;
}

void WriteMemCardSlotEntry(std::span<std::uint8_t> card, int slot, std::string_view filename)
{
    if (card.size() != kMemCardSize || slot < 1 || std::cmp_greater(slot, kMemCardSlotCount))
    {
        return;
    }
    std::uint8_t* frame = card.data() + (static_cast<std::size_t>(slot) * kMemCardFrameSize);
    std::memset(frame, 0, kMemCardFrameSize);
    core::WriteLe32(frame, kBlockStateInUseFirst);
    core::WriteLe32(frame + kDirSizeOffset, static_cast<std::uint32_t>(kMemCardBlockSize));
    core::WriteLe16(frame + kDirNextOffset, kNextBlockEnd);
    const std::size_t len = std::min(filename.size(), kDirNameCapacity);
    if (len > 0U)
    {
        std::memcpy(frame + kDirNameOffset, filename.data(), len);
    }
    UpdateFrameChecksum(frame);
}

bool CaptureMemCardSnapshot(std::vector<std::uint8_t>& out)
{
    return ActiveConsole()->memcards.CaptureSnapshot(out);
}

bool RestoreMemCardSnapshot(std::span<const std::uint8_t> data)
{
    return ActiveConsole()->memcards.RestoreSnapshot(data);
}

} // namespace psx

// NOLINTBEGIN(bugprone-reserved-identifier,readability-identifier-naming)
extern "C"
{
    void _bu_init(void)
    {
        psx::ActiveConsole()->memcards.BuInit();
    }

    std::int32_t _card_auto(std::int32_t val)
    {
        return val;
    }

    std::int32_t _card_info(std::int32_t chan)
    {
        return psx::ActiveConsole()->memcards.CardInfo(chan);
    }

    std::int32_t _card_load(std::int32_t chan)
    {
        return psx::ActiveConsole()->memcards.CardLoad(chan);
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
        return psx::ActiveConsole()->memcards.LastChan();
    }

    void InitCARD2([[maybe_unused]] psx_long_t val) {}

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
        return psx::ActiveConsole()->memcards.WriteSector(chan, block, buf);
    }

    std::int32_t _card_read(std::int32_t chan, std::int32_t block, unsigned char* buf)
    {
        return psx::ActiveConsole()->memcards.ReadSector(chan, block, buf);
    }

    std::int32_t _card_sector_write(std::int32_t chan, std::int32_t block, unsigned char* buf)
    {
        return psx::ActiveConsole()->memcards.WriteSectorVerified(chan, block, buf);
    }

    struct DIRENTRY* my_firstfile(const char* dir_path, struct DIRENTRY* first_entry)
    {
        if (first_entry == nullptr)
        {
            return nullptr;
        }
        psx::MemCardDirEntry entry{};
        if (!psx::ActiveConsole()->memcards.FirstFile(dir_path, entry))
        {
            return nullptr;
        }
        psx::CopyDirEntry(entry, *first_entry);
        return first_entry;
    }

    struct DIRENTRY* my_nextfile(struct DIRENTRY* out_entry)
    {
        if (out_entry == nullptr)
        {
            return nullptr;
        }
        psx::MemCardDirEntry entry{};
        if (!psx::ActiveConsole()->memcards.NextFile(entry))
        {
            return nullptr;
        }
        psx::CopyDirEntry(entry, *out_entry);
        return out_entry;
    }

    psx_long_t my_erase(char* path)
    {
        return psx::ActiveConsole()->memcards.Erase(path);
    }

    psx_long_t my_format(char* fs)
    {
        return psx::ActiveConsole()->memcards.Format(fs);
    }

#ifdef _WIN32
    int PsxBackend_Open(const char* devname, int flag, ...)
    {
        return psx::ActiveConsole()->memcards.Open(devname, flag);
    }

    int PsxBackend_Read(int fd, void* buf, unsigned int n)
    {
        return static_cast<int>(psx::ActiveConsole()->memcards.Read(fd, buf, n));
    }

    int PsxBackend_Write(int fd, const void* buf, unsigned int n)
    {
        return static_cast<int>(psx::ActiveConsole()->memcards.Write(fd, buf, n));
    }
#else
    int PsxBackend_Open(const char* devname, int flag)
    {
        return psx::ActiveConsole()->memcards.Open(devname, flag);
    }

    long PsxBackend_Read(long fd, void* buf, long n)
    {
        if (n < 0)
        {
            return -1;
        }
        return psx::ActiveConsole()->memcards.Read(static_cast<int>(fd), buf,
                                                   static_cast<std::size_t>(n));
    }

    int PsxBackend_Write(int fd, char* buf, int n)
    {
        if (n < 0)
        {
            return -1;
        }
        return static_cast<int>(
            psx::ActiveConsole()->memcards.Write(fd, buf, static_cast<std::size_t>(n)));
    }
#endif

    int PsxBackend_Close(int fd)
    {
        return psx::ActiveConsole()->memcards.Close(fd);
    }

    unsigned long PsxBackend_Lseek(int fd, unsigned int offset, int flag)
    {
        return psx::ActiveConsole()->memcards.Lseek(fd, offset, flag);
    }

    long PsxBackend_Ioctl([[maybe_unused]] int fd, [[maybe_unused]] int com,
                          [[maybe_unused]] int arg)
    {
        return -1;
    }
}
// NOLINTEND(bugprone-reserved-identifier,readability-identifier-naming)
