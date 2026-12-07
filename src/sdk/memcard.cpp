#include "sdk/memcard.h"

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
#include <system_error>
#include <utility>

extern "C" {
void Psyz_KernelRaise(unsigned int desc, unsigned int spec);
}

namespace {
constexpr int kPortCount = 2;
constexpr int kMaxOpenFiles = 16;
constexpr int kCardFdBase = 0x1000;

constexpr std::uint32_t kBlockStateInUseFirst = 0x51U;
constexpr std::uint32_t kBlockStateInUseMid = 0x52U;
constexpr std::uint32_t kBlockStateInUseLast = 0x53U;
constexpr std::uint32_t kBlockStateFree = 0xA0U;
constexpr std::uint32_t kBlockStateMask = 0xF0U;
constexpr std::uint16_t kNextBlockEnd = 0xFFFFU;

constexpr std::size_t kBrokenSectorFramesBegin = 16;
constexpr std::size_t kBrokenSectorFramesEnd = 36;
constexpr std::size_t kTestSectorFrame = 63;
constexpr std::size_t kDirNameOffset = 0x0A;
constexpr std::size_t kDirNameCapacity = 20;
constexpr std::size_t kMaxFilenameLen = 19;

constexpr int kFlagCreat = 0x0200;
constexpr int kFlagTrunc = 0x0400;
constexpr int kFlagAsync = 0x8000;

constexpr unsigned int kHwCard = 0xF0000011U;
constexpr unsigned int kSwCard = 0xF4000001U;
constexpr unsigned int kEvSpIoe = 0x0004U;
constexpr unsigned int kEvSpTimeout = 0x0100U;

struct CardImage {
    std::array<std::uint8_t, bof3::kMemCardSize> data{};
    bool loaded = false;
    bool dirty = false;
};

struct OpenFile {
    bool in_use = false;
    int port = 0;
    int first_slot = 0;
    std::uint32_t size = 0;
    std::uint32_t offset = 0;
    int flags = 0;
};

struct SearchState {
    bool active = false;
    int port = 0;
    int next_slot = 0;
    std::string pattern;
};

struct ParsedPath {
    int port = 0;
    std::string_view name;
};

std::filesystem::path g_save_dir;
std::array<CardImage, kPortCount> g_cards;
std::array<OpenFile, kMaxOpenFiles> g_files;
SearchState g_search;
long g_last_chan = 0;

std::uint16_t ReadU16(const std::uint8_t* ptr) {
    return static_cast<std::uint16_t>(ptr[0]) |
           static_cast<std::uint16_t>(static_cast<std::uint16_t>(ptr[1]) << 8U);
}

void WriteU16(std::uint8_t* ptr, std::uint16_t value) {
    ptr[0] = static_cast<std::uint8_t>(value & 0xFFU);
    ptr[1] = static_cast<std::uint8_t>((value >> 8U) & 0xFFU);
}

std::uint32_t ReadU32(const std::uint8_t* ptr) {
    return static_cast<std::uint32_t>(ptr[0]) | (static_cast<std::uint32_t>(ptr[1]) << 8U) |
           (static_cast<std::uint32_t>(ptr[2]) << 16U) |
           (static_cast<std::uint32_t>(ptr[3]) << 24U);
}

void WriteU32(std::uint8_t* ptr, std::uint32_t value) {
    ptr[0] = static_cast<std::uint8_t>(value & 0xFFU);
    ptr[1] = static_cast<std::uint8_t>((value >> 8U) & 0xFFU);
    ptr[2] = static_cast<std::uint8_t>((value >> 16U) & 0xFFU);
    ptr[3] = static_cast<std::uint8_t>((value >> 24U) & 0xFFU);
}

std::uint8_t* FramePtr(CardImage& card, std::size_t frame) {
    return card.data.data() + (frame * bof3::kMemCardFrameSize);
}

const std::uint8_t* FramePtr(const CardImage& card, std::size_t frame) {
    return card.data.data() + (frame * bof3::kMemCardFrameSize);
}

void UpdateFrameChecksum(std::uint8_t* frame) {
    const std::span<const std::uint8_t, bof3::kMemCardFrameSize> view(frame,
                                                                      bof3::kMemCardFrameSize);
    frame[bof3::kMemCardFrameSize - 1] = bof3::MemCardFrameChecksum(view);
}

bool VerifyHeader(const CardImage& card) {
    const std::uint8_t* header = FramePtr(card, 0);
    if (header[0] != 'M' || header[1] != 'C') {
        return false;
    }
    const std::span<const std::uint8_t, bof3::kMemCardFrameSize> view(header,
                                                                      bof3::kMemCardFrameSize);
    return header[bof3::kMemCardFrameSize - 1] == bof3::MemCardFrameChecksum(view);
}

void FormatCardData(CardImage& card) {
    card.data.fill(0);
    std::uint8_t* header = FramePtr(card, 0);
    header[0] = 'M';
    header[1] = 'C';
    UpdateFrameChecksum(header);

    for (std::size_t slot = 0; slot < bof3::kMemCardSlotCount; ++slot) {
        std::uint8_t* entry = FramePtr(card, slot + 1);
        WriteU32(entry, kBlockStateFree);
        WriteU16(entry + 8, kNextBlockEnd);
        UpdateFrameChecksum(entry);
    }
    for (std::size_t frame = kBrokenSectorFramesBegin; frame < kBrokenSectorFramesEnd; ++frame) {
        std::uint8_t* entry = FramePtr(card, frame);
        WriteU32(entry, 0xFFFFFFFFU);
        WriteU16(entry + 8, kNextBlockEnd);
        UpdateFrameChecksum(entry);
    }
    std::uint8_t* test_sector = FramePtr(card, kTestSectorFrame);
    std::memcpy(test_sector, header, bof3::kMemCardFrameSize);
    card.loaded = true;
}

std::filesystem::path CardPath(int port) {
    return g_save_dir / (port == 0 ? "card1.mcr" : "card2.mcr");
}

bool PersistCard(int port) {
    CardImage& card = g_cards[static_cast<std::size_t>(port)];
    if (g_save_dir.empty()) {
        card.dirty = false;
        return true;
    }
    std::error_code ec;
    std::filesystem::create_directories(g_save_dir, ec);
    if (ec) {
        bof3::Log::Warn("memcard", R"(cannot create save directory "{}": {})", g_save_dir.string(),
                        ec.message());
        return false;
    }
    const std::filesystem::path target = CardPath(port);
    const std::filesystem::path temp = target.string() + ".tmp";
    std::FILE* file = std::fopen(temp.string().c_str(), "wb");
    if (file == nullptr) {
        bof3::Log::Warn("memcard", R"(cannot open "{}" for writing)", temp.string());
        return false;
    }
    const std::size_t written = std::fwrite(card.data.data(), 1, card.data.size(), file);
    const bool flushed = std::fflush(file) == 0;
    const bool closed = std::fclose(file) == 0 && flushed;
    if (written != card.data.size() || !closed) {
        std::filesystem::remove(temp, ec);
        bof3::Log::Warn("memcard", R"(short write saving "{}")", target.string());
        return false;
    }
    std::filesystem::rename(temp, target, ec);
    if (ec) {
        std::filesystem::remove(temp, ec);
        bof3::Log::Warn("memcard", R"(cannot commit "{}": {})", target.string(), ec.message());
        return false;
    }
    card.dirty = false;
    return true;
}

void EnsureCardLoaded(int port) {
    CardImage& card = g_cards[static_cast<std::size_t>(port)];
    if (card.loaded) {
        return;
    }
    if (!g_save_dir.empty()) {
        const std::filesystem::path target = CardPath(port);
        std::error_code ec;
        if (std::filesystem::exists(target, ec) &&
            std::filesystem::file_size(target, ec) == bof3::kMemCardSize) {
            std::FILE* file = std::fopen(target.string().c_str(), "rb");
            if (file != nullptr) {
                const std::size_t read = std::fread(card.data.data(), 1, card.data.size(), file);
                std::fclose(file);
                if (read == card.data.size() && VerifyHeader(card)) {
                    card.loaded = true;
                    card.dirty = false;
                    return;
                }
                bof3::Log::Warn("memcard", R"("{}" has an invalid header; using a blank card)",
                                target.string());
            }
        }
    }
    FormatCardData(card);
    card.dirty = false;
}

std::optional<ParsedPath> ParseBuPath(std::string_view path, bool allow_no_colon) {
    int port = -1;
    std::size_t prefix = 0;
    if (path.starts_with("bu00:")) {
        port = 0;
        prefix = 5;
    } else if (path.starts_with("bu10:")) {
        port = 1;
        prefix = 5;
    } else if (allow_no_colon && path == "bu00") {
        return ParsedPath{0, {}};
    } else if (allow_no_colon && path == "bu10") {
        return ParsedPath{1, {}};
    } else {
        return std::nullopt;
    }
    std::string_view name = path.substr(prefix);
    while (!name.empty() && (name.front() == '/' || name.front() == '\\')) {
        name.remove_prefix(1);
    }
    return ParsedPath{port, name};
}

bool WildcardMatch(std::string_view pattern, std::string_view text) {
    if (pattern.empty()) {
        return true;
    }
    std::size_t p = 0;
    std::size_t t = 0;
    std::size_t star = std::string_view::npos;
    std::size_t match = 0;
    while (t < text.size()) {
        if (p < pattern.size() && (pattern[p] == '?' || pattern[p] == text[t])) {
            ++p;
            ++t;
        } else if (p < pattern.size() && pattern[p] == '*') {
            star = p++;
            match = t;
        } else if (star != std::string_view::npos) {
            p = star + 1;
            t = ++match;
        } else {
            return false;
        }
    }
    while (p < pattern.size() && pattern[p] == '*') {
        ++p;
    }
    return p == pattern.size();
}

bool IsSlotFree(const std::uint8_t* entry) {
    return (ReadU32(entry) & kBlockStateMask) == kBlockStateFree;
}

std::string_view SlotName(const std::uint8_t* entry) {
    const auto* raw = reinterpret_cast<const char*>(entry + kDirNameOffset);
    std::size_t len = 0;
    while (len < kDirNameCapacity && raw[len] != '\0') {
        ++len;
    }
    return {raw, len};
}

int FindFileSlot(const CardImage& card, std::string_view name) {
    for (std::size_t slot = 0; slot < bof3::kMemCardSlotCount; ++slot) {
        const std::uint8_t* entry = FramePtr(card, slot + 1);
        if (ReadU32(entry) == kBlockStateInUseFirst && SlotName(entry) == name) {
            return static_cast<int>(slot);
        }
    }
    return -1;
}

std::size_t CollectBlockChain(const CardImage& card, int first_slot,
                              std::array<int, bof3::kMemCardSlotCount>& out) {
    std::size_t count = 0;
    std::uint32_t visited = 0;
    int slot = first_slot;
    while (slot >= 0 && std::cmp_less(slot, bof3::kMemCardSlotCount)) {
        const std::uint32_t bit = 1U << static_cast<unsigned>(slot);
        if ((visited & bit) != 0 || count >= bof3::kMemCardSlotCount) {
            break;
        }
        visited |= bit;
        out[count++] = slot;
        const std::uint16_t next = ReadU16(FramePtr(card, static_cast<std::size_t>(slot) + 1) + 8);
        if (next == kNextBlockEnd) {
            break;
        }
        slot = static_cast<int>(next);
    }
    return count;
}

void WriteAllocatedSlot(CardImage& card, int slot_index, std::size_t idx, std::size_t blocks,
                        int next_slot, std::string_view name) {
    const auto slot = static_cast<std::size_t>(slot_index);
    std::memset(card.data.data() + ((slot + 1) * bof3::kMemCardBlockSize), 0,
                bof3::kMemCardBlockSize);
    std::uint8_t* entry = FramePtr(card, slot + 1);
    std::memset(entry, 0, bof3::kMemCardFrameSize);
    std::uint32_t state = kBlockStateInUseMid;
    if (idx == 0) {
        state = kBlockStateInUseFirst;
    } else if (idx + 1 == blocks) {
        state = kBlockStateInUseLast;
    }
    WriteU32(entry, state);
    if (idx == 0) {
        WriteU32(entry + 4, static_cast<std::uint32_t>(blocks * bof3::kMemCardBlockSize));
        const std::size_t name_len = std::min(name.size(), kMaxFilenameLen);
        std::memcpy(entry + kDirNameOffset, name.data(), name_len);
    }
    WriteU16(entry + 8, idx + 1 == blocks ? kNextBlockEnd : static_cast<std::uint16_t>(next_slot));
    UpdateFrameChecksum(entry);
}

int AllocateFile(CardImage& card, std::string_view name, std::size_t blocks) {
    if (name.empty() || blocks == 0 || blocks > bof3::kMemCardSlotCount) {
        return -1;
    }
    std::array<int, bof3::kMemCardSlotCount> free_slots{};
    std::size_t found = 0;
    for (std::size_t slot = 0; slot < bof3::kMemCardSlotCount && found < blocks; ++slot) {
        if (IsSlotFree(FramePtr(card, slot + 1))) {
            free_slots[found++] = static_cast<int>(slot);
        }
    }
    if (found < blocks) {
        return -1;
    }
    for (std::size_t i = 0; i < blocks; ++i) {
        const int next = i + 1 < blocks ? free_slots[i + 1] : -1;
        WriteAllocatedSlot(card, free_slots[i], i, blocks, next, name);
    }
    card.dirty = true;
    return free_slots[0];
}

void EraseFile(CardImage& card, int first_slot) {
    std::array<int, bof3::kMemCardSlotCount> chain{};
    const std::size_t count = CollectBlockChain(card, first_slot, chain);
    for (std::size_t i = 0; i < count; ++i) {
        std::uint8_t* entry = FramePtr(card, static_cast<std::size_t>(chain[i]) + 1);
        std::memset(entry, 0, bof3::kMemCardFrameSize);
        WriteU32(entry, kBlockStateFree);
        WriteU16(entry + 8, kNextBlockEnd);
        UpdateFrameChecksum(entry);
    }
    card.dirty = true;
}

OpenFile* LookupFd(int fd) {
    const int index = fd - kCardFdBase;
    if (index < 0 || index >= kMaxOpenFiles) {
        return nullptr;
    }
    OpenFile& file = g_files[static_cast<std::size_t>(index)];
    return file.in_use ? &file : nullptr;
}

int AllocFdSlot(int port, int first_slot, std::uint32_t size, int flags) {
    for (int i = 0; i < kMaxOpenFiles; ++i) {
        OpenFile& slot = g_files[static_cast<std::size_t>(i)];
        if (!slot.in_use) {
            slot = OpenFile{true, port, first_slot, size, 0, flags};
            return kCardFdBase + i;
        }
    }
    return -1;
}

std::size_t TransferFileData(CardImage& card, OpenFile& file, std::uint8_t* buf, std::size_t count,
                             bool is_write) {
    std::array<int, bof3::kMemCardSlotCount> chain{};
    const std::size_t chain_len = CollectBlockChain(card, file.first_slot, chain);
    const std::size_t max_bytes =
        std::min<std::size_t>(file.size, chain_len * bof3::kMemCardBlockSize);
    std::size_t done = 0;
    while (done < count && file.offset < max_bytes) {
        const std::size_t block_idx = file.offset / bof3::kMemCardBlockSize;
        const std::size_t in_block = file.offset % bof3::kMemCardBlockSize;
        const std::size_t chunk =
            std::min({count - done, max_bytes - file.offset, bof3::kMemCardBlockSize - in_block});
        const std::size_t card_offset =
            ((static_cast<std::size_t>(chain[block_idx]) + 1U) * bof3::kMemCardBlockSize) +
            in_block;
        if (is_write) {
            std::memcpy(card.data.data() + card_offset, buf + done, chunk);
        } else {
            std::memcpy(buf + done, card.data.data() + card_offset, chunk);
        }
        done += chunk;
        file.offset += static_cast<std::uint32_t>(chunk);
    }
    if (is_write && done > 0) {
        card.dirty = true;
    }
    return done;
}

bool ValidateChan(long chan) {
    const auto card_no = static_cast<unsigned int>(chan & 15);
    const auto port_no = static_cast<unsigned int>(chan >> 4);
    return card_no < 4U && port_no < static_cast<unsigned int>(kPortCount);
}

long RaiseCardOp(unsigned int sw_desc, long chan) {
    if (!ValidateChan(chan)) {
        return 0;
    }
    g_last_chan = chan;
    const unsigned int spec = (chan & 15) != 0 ? kEvSpTimeout : kEvSpIoe;
    if (sw_desc != 0) {
        Psyz_KernelRaise(sw_desc, spec);
    }
    Psyz_KernelRaise(kHwCard, spec);
    return 1;
}

bool AdvanceSearch(struct DIRENTRY* out_entry) {
    if (!g_search.active || out_entry == nullptr) {
        return false;
    }
    EnsureCardLoaded(g_search.port);
    const CardImage& card = g_cards[static_cast<std::size_t>(g_search.port)];
    while (std::cmp_less(g_search.next_slot, bof3::kMemCardSlotCount)) {
        const int slot = g_search.next_slot++;
        const std::uint8_t* entry = FramePtr(card, static_cast<std::size_t>(slot) + 1);
        if (ReadU32(entry) != kBlockStateInUseFirst) {
            continue;
        }
        const std::string_view name = SlotName(entry);
        if (!WildcardMatch(g_search.pattern, name)) {
            continue;
        }
        std::memset(out_entry, 0, sizeof(*out_entry));
        const std::size_t copy_len = std::min(name.size(), kMaxFilenameLen);
        std::memcpy(out_entry->name, name.data(), copy_len);
        out_entry->attr = static_cast<int>(kBlockStateInUseFirst);
        out_entry->size = static_cast<int>(ReadU32(entry + 4));
        return true;
    }
    g_search.active = false;
    return false;
}

int OpenCardPath(const char* devname, int flag) {
    if (devname == nullptr) {
        return -1;
    }
    const auto parsed = ParseBuPath(devname, false);
    if (!parsed || parsed->name.empty()) {
        return -1;
    }
    EnsureCardLoaded(parsed->port);
    CardImage& card = g_cards[static_cast<std::size_t>(parsed->port)];
    const std::string_view name =
        parsed->name.substr(0, std::min(parsed->name.size(), kMaxFilenameLen));
    int slot = FindFileSlot(card, name);
    if ((flag & kFlagCreat) != 0) {
        if (slot >= 0) {
            if ((flag & kFlagTrunc) == 0) {
                return -1;
            }
            EraseFile(card, slot);
        }
        const auto requested =
            static_cast<std::size_t>((static_cast<unsigned>(flag) >> 16U) & 0xFFFFU);
        const std::size_t blocks = requested == 0 ? 1U : requested;
        slot = AllocateFile(card, name, blocks);
        if (slot < 0) {
            return -1;
        }
        PersistCard(parsed->port);
    } else if (slot < 0) {
        return -1;
    }
    const std::uint32_t size = ReadU32(FramePtr(card, static_cast<std::size_t>(slot) + 1) + 4);
    return AllocFdSlot(parsed->port, slot, size, flag);
}

long ReadCardFd(int fd, void* buf, std::size_t count) {
    OpenFile* file = LookupFd(fd);
    if (file == nullptr || buf == nullptr) {
        return -1;
    }
    EnsureCardLoaded(file->port);
    CardImage& card = g_cards[static_cast<std::size_t>(file->port)];
    const std::size_t read =
        TransferFileData(card, *file, static_cast<std::uint8_t*>(buf), count, false);
    if ((file->flags & kFlagAsync) != 0) {
        Psyz_KernelRaise(kSwCard, kEvSpIoe);
    }
    return static_cast<long>(read);
}

int WriteCardFd(int fd, const void* buf, std::size_t count) {
    OpenFile* file = LookupFd(fd);
    if (file == nullptr || buf == nullptr) {
        return -1;
    }
    EnsureCardLoaded(file->port);
    CardImage& card = g_cards[static_cast<std::size_t>(file->port)];
    const std::size_t written = TransferFileData(
        card, *file, const_cast<std::uint8_t*>(static_cast<const std::uint8_t*>(buf)), count, true);
    if (card.dirty) {
        PersistCard(file->port);
    }
    if ((file->flags & kFlagAsync) != 0) {
        Psyz_KernelRaise(kSwCard, kEvSpIoe);
    }
    return static_cast<int>(written);
}

}  // namespace

namespace bof3 {

std::filesystem::path ResolveSaveDir(const std::filesystem::path& settings_dir, bool headless) {
    if (const char* env_dir = std::getenv("BOF3_SAVE_DIR");
        env_dir != nullptr && env_dir[0] != '\0') {
        return {env_dir};
    }
    if (headless || settings_dir.empty()) {
        return {};
    }
    return settings_dir / "saves";
}

void ConfigureMemCards(const std::filesystem::path& save_dir) {
    g_save_dir = save_dir;
    ResetMemCards();
}

void ResetMemCards() {
    for (OpenFile& file : g_files) {
        file = OpenFile{};
    }
    g_search = SearchState{};
    for (CardImage& card : g_cards) {
        card.loaded = false;
        card.dirty = false;
    }
    for (int port = 0; port < kPortCount; ++port) {
        EnsureCardLoaded(port);
    }
}

std::span<const std::uint8_t> MemCardData(int port) {
    if (port < 0 || port >= kPortCount) {
        return {};
    }
    EnsureCardLoaded(port);
    return g_cards[static_cast<std::size_t>(port)].data;
}

std::uint8_t MemCardFrameChecksum(std::span<const std::uint8_t, kMemCardFrameSize> frame) {
    std::uint8_t checksum = 0;
    for (std::size_t i = 0; i < kMemCardFrameSize - 1; ++i) {
        checksum ^= frame[i];
    }
    return checksum;
}

}  // namespace bof3

extern "C" {

void _bu_init(void) {  // NOLINT(bugprone-reserved-identifier): PS1 BIOS API
    for (int port = 0; port < kPortCount; ++port) {
        EnsureCardLoaded(port);
    }
}

long _card_auto(long val) {  // NOLINT(bugprone-reserved-identifier): PS1 BIOS API
    return val;
}

long _card_info(long chan) {  // NOLINT(bugprone-reserved-identifier): PS1 BIOS API
    return RaiseCardOp(kSwCard, chan);
}

long _card_load(long chan) {  // NOLINT(bugprone-reserved-identifier): PS1 BIOS API
    return RaiseCardOp(kSwCard, chan);
}

void _new_card(void) {}  // NOLINT(bugprone-reserved-identifier): PS1 BIOS API

long _card_status(
    [[maybe_unused]] long drv) {  // NOLINT(bugprone-reserved-identifier): PS1 BIOS API
    return 1;
}

long _card_wait([[maybe_unused]] long drv) {  // NOLINT(bugprone-reserved-identifier): PS1 BIOS API
    return 1;
}

unsigned long _card_chan(void) {  // NOLINT(bugprone-reserved-identifier): PS1 BIOS API
    return static_cast<unsigned long>(g_last_chan);
}

void InitCARD2([[maybe_unused]] long val) {}

long StartCARD2(void) {
    return 1;
}

long StopCARD2(void) {
    return 1;
}

void _ExitCard(void) {}  // NOLINT(bugprone-reserved-identifier): PS1 BIOS API

long _card_write(long chan, long block,  // NOLINT(bugprone-reserved-identifier): PS1 BIOS API
                 unsigned char* buf) {
    if (!ValidateChan(chan) || block < 0 ||
        std::cmp_greater_equal(block, bof3::kMemCardFrameCount)) {
        return 0;
    }
    if ((chan & 15) == 0 && buf != nullptr) {
        const int port = static_cast<int>(chan >> 4);
        EnsureCardLoaded(port);
        CardImage& card = g_cards[static_cast<std::size_t>(port)];
        std::memcpy(FramePtr(card, static_cast<std::size_t>(block)), buf, bof3::kMemCardFrameSize);
        card.dirty = true;
        PersistCard(port);
    }
    return RaiseCardOp(0, chan);
}

long _card_read(long chan, long block,  // NOLINT(bugprone-reserved-identifier): PS1 BIOS API
                unsigned char* buf) {
    if (!ValidateChan(chan) || block < 0 ||
        std::cmp_greater_equal(block, bof3::kMemCardFrameCount)) {
        return 0;
    }
    if ((chan & 15) == 0 && buf != nullptr) {
        const int port = static_cast<int>(chan >> 4);
        EnsureCardLoaded(port);
        const CardImage& card = g_cards[static_cast<std::size_t>(port)];
        std::memcpy(buf, FramePtr(card, static_cast<std::size_t>(block)), bof3::kMemCardFrameSize);
    }
    return RaiseCardOp(0, chan);
}

long _card_sector_write(long chan,
                        long block,  // NOLINT(bugprone-reserved-identifier): PS1 BIOS API
                        unsigned char* buf) {
    if (buf == nullptr) {
        return 0;
    }
    UpdateFrameChecksum(buf);
    if (_card_write(chan, block, buf) != 1) {
        return 0;
    }
    std::array<unsigned char, bof3::kMemCardFrameSize> verify{};
    if (_card_read(chan, block, verify.data()) != 1) {
        return 0;
    }
    return buf[bof3::kMemCardFrameSize - 1] == bof3::MemCardFrameChecksum(verify) ? 1 : 0;
}

struct DIRENTRY* my_firstfile(const char* dir_path, struct DIRENTRY* first_entry) {
    if (dir_path == nullptr || first_entry == nullptr) {
        return nullptr;
    }
    const auto parsed = ParseBuPath(dir_path, true);
    if (!parsed) {
        return nullptr;
    }
    g_search = SearchState{true, parsed->port, 0, std::string(parsed->name)};
    return AdvanceSearch(first_entry) ? first_entry : nullptr;
}

struct DIRENTRY* my_nextfile(struct DIRENTRY* out_entry) {
    return AdvanceSearch(out_entry) ? out_entry : nullptr;
}

long my_erase(const char* path) {
    if (path == nullptr) {
        return 0;
    }
    const auto parsed = ParseBuPath(path, false);
    if (!parsed || parsed->name.empty()) {
        return 0;
    }
    EnsureCardLoaded(parsed->port);
    CardImage& card = g_cards[static_cast<std::size_t>(parsed->port)];
    const int slot = FindFileSlot(card, parsed->name);
    if (slot < 0) {
        return 0;
    }
    EraseFile(card, slot);
    PersistCard(parsed->port);
    return 1;
}

long my_format(const char* fs) {
    if (fs == nullptr) {
        return 0;
    }
    const auto parsed = ParseBuPath(fs, true);
    if (!parsed) {
        return 0;
    }
    CardImage& card = g_cards[static_cast<std::size_t>(parsed->port)];
    FormatCardData(card);
    card.dirty = true;
    PersistCard(parsed->port);
    return 1;
}

#ifdef _WIN32
int psyz_open(const char* devname, int flag, ...) {
    return OpenCardPath(devname, flag);
}

int psyz_read(int fd, void* buf, unsigned int n) {
    return static_cast<int>(ReadCardFd(fd, buf, n));
}

int psyz_write(int fd, const void* buf, unsigned int n) {
    return WriteCardFd(fd, buf, n);
}
#else
int psyz_open(const char* devname, int flag) {
    return OpenCardPath(devname, flag);
}

long psyz_read(long fd, void* buf, long n) {
    if (n < 0) {
        return -1;
    }
    return ReadCardFd(static_cast<int>(fd), buf, static_cast<std::size_t>(n));
}

int psyz_write(int fd, char* buf, int n) {
    if (n < 0) {
        return -1;
    }
    return WriteCardFd(fd, buf, static_cast<std::size_t>(n));
}
#endif

int psyz_close(int fd) {
    OpenFile* file = LookupFd(fd);
    if (file == nullptr) {
        return -1;
    }
    if (g_cards[static_cast<std::size_t>(file->port)].dirty) {
        PersistCard(file->port);
    }
    *file = OpenFile{};
    return 0;
}

unsigned long psyz_lseek(int fd, unsigned int offset, int flag) {
    OpenFile* file = LookupFd(fd);
    if (file == nullptr) {
        return static_cast<unsigned long>(-1);
    }
    std::int64_t target = 0;
    const auto signed_offset = static_cast<std::int32_t>(offset);
    if (flag == SEEK_SET) {
        target = static_cast<std::int64_t>(offset);
    } else if (flag == SEEK_CUR) {
        target = static_cast<std::int64_t>(file->offset) + signed_offset;
    } else if (flag == SEEK_END) {
        target = static_cast<std::int64_t>(file->size) + signed_offset;
    } else {
        return static_cast<unsigned long>(-1);
    }
    if (target < 0 || std::cmp_greater(target, file->size)) {
        return static_cast<unsigned long>(-1);
    }
    file->offset = static_cast<std::uint32_t>(target);
    return file->offset;
}

long psyz_ioctl([[maybe_unused]] int fd, [[maybe_unused]] int com, [[maybe_unused]] int arg) {
    return -1;
}

}  // extern "C"
