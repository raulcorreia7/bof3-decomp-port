#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

namespace psx
{

inline constexpr std::size_t kMemCardSize = 128U * 1024U;
inline constexpr std::size_t kMemCardFrameSize = 128U;
inline constexpr std::size_t kMemCardBlockSize = 8192U;
inline constexpr std::size_t kMemCardBlockCount = 16U;
inline constexpr std::size_t kMemCardSlotCount = 15U;
inline constexpr std::size_t kMemCardFrameCount = kMemCardSize / kMemCardFrameSize;

using MemCardWriteSinkFn = bool (*)(const std::filesystem::path& path,
                                    std::span<const std::uint8_t> data);

struct MemCardDirEntry
{
    std::array<char, 20> name{};
    std::int32_t attr = 0;
    std::int32_t size = 0;
};

class MemoryCards
{
public:
    static constexpr int kPortCount = 2;
    static constexpr int kMaxOpenFiles = 16;

    using RaiseEventFn = void (*)(std::uint32_t desc, std::uint32_t spec);

    void Configure(const std::filesystem::path& save_dir);

    void SetWriteSink(MemCardWriteSinkFn sink) noexcept { m_write_sink = sink; }

    void SetEventSink(RaiseEventFn sink) noexcept { m_raise_event = sink; }

    void Reset();
    void BuInit();

    [[nodiscard]] std::span<const std::uint8_t> Data(int port);

    std::int32_t CardInfo(std::int32_t chan, RaiseEventFn fallback_raise = nullptr);
    std::int32_t CardLoad(std::int32_t chan, RaiseEventFn fallback_raise = nullptr);

    [[nodiscard]] std::uint32_t LastChan() const noexcept
    {
        return static_cast<std::uint32_t>(m_last_chan);
    }

    std::int32_t ReadSector(std::int32_t chan, std::int32_t block, std::uint8_t* buf,
                            RaiseEventFn fallback_raise = nullptr);
    std::int32_t WriteSector(std::int32_t chan, std::int32_t block, const std::uint8_t* buf,
                             RaiseEventFn fallback_raise = nullptr);
    std::int32_t WriteSectorVerified(std::int32_t chan, std::int32_t block, std::uint8_t* buf,
                                     RaiseEventFn fallback_raise = nullptr);

    bool FirstFile(const char* dir_path, MemCardDirEntry& out_entry);
    bool NextFile(MemCardDirEntry& out_entry);
    std::int32_t Erase(const char* path);
    std::int32_t Format(const char* fs);

    int Open(const char* devname, int flag);
    std::int32_t Read(int fd, void* buf, std::size_t count, RaiseEventFn fallback_raise = nullptr);
    std::int32_t Write(int fd, const void* buf, std::size_t count,
                       RaiseEventFn fallback_raise = nullptr);
    int Close(int fd);
    std::uint32_t Lseek(int fd, std::uint32_t offset, int flag);

    [[nodiscard]] static constexpr std::size_t SnapshotSize() noexcept
    {
        return static_cast<std::size_t>(kPortCount) * kMemCardSize;
    }

    [[nodiscard]] bool CaptureSnapshot(std::vector<std::uint8_t>& out);
    [[nodiscard]] bool RestoreSnapshot(std::span<const std::uint8_t> data);

private:
    struct CardImage
    {
        std::array<std::uint8_t, kMemCardSize> data{};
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

    [[nodiscard]] std::filesystem::path CardPath(int port) const;
    bool PersistCard(int port);
    bool TryLoadCardFromDisk(int port, CardImage& card) const;
    void EnsureCardLoaded(int port);
    OpenFile* LookupFd(int fd);
    int AllocFdSlot(int port, int first_slot, std::uint32_t size, int flags);
    void RaiseEvent(std::uint32_t desc, std::uint32_t spec, RaiseEventFn fallback_raise) const;
    std::int32_t RaiseCardOp(std::uint32_t sw_desc, std::int32_t chan, RaiseEventFn fallback_raise);
    std::int32_t TransferCardSector(std::int32_t chan, std::int32_t block, std::uint8_t* buf,
                                    bool is_write, RaiseEventFn fallback_raise);
    bool AdvanceSearch(MemCardDirEntry& out_entry);
    int CreateCardFile(CardImage& card, int port, int existing_slot, std::string_view name,
                       int flag);
    std::int32_t TransferCardFd(int fd, void* buf, std::size_t count, bool is_write,
                                RaiseEventFn fallback_raise);

    std::filesystem::path m_save_dir;
    std::array<CardImage, kPortCount> m_cards{};
    std::array<OpenFile, kMaxOpenFiles> m_files{};
    SearchState m_search{};
    std::int32_t m_last_chan = 0;
    MemCardWriteSinkFn m_write_sink = nullptr;
    RaiseEventFn m_raise_event = nullptr;
};

// Resolve the memory card save directory: BOF3_SAVE_DIR overrides everything;
// otherwise headless runs stay strictly in memory, and windowed runs use <settings_dir>/saves.
std::filesystem::path ResolveSaveDir(const std::filesystem::path& settings_dir, bool headless);

// Configure where card1.mcr and card2.mcr are persisted.
// An empty path keeps both cards strictly in memory.
void ConfigureMemCards(const std::filesystem::path& save_dir);

// Optional async persistence hook installed by the engine layer.
// Passing nullptr restores synchronous core::WriteFileAtomic persistence.
void SetMemCardWriteSink(MemCardWriteSinkFn sink);

// Reset both cards in memory, reloading from the configured save directory if set.
void ResetMemCards();

// Read-only view of a card's raw 128 KB image (port 0 = card1.mcr, port 1 = card2.mcr).
std::span<const std::uint8_t> MemCardData(int port);

// Compute the PS1 127-byte XOR checksum for a 128-byte memory card frame.
std::uint8_t MemCardFrameChecksum(std::span<const std::uint8_t, kMemCardFrameSize> frame);

[[nodiscard]] bool CaptureMemCardSnapshot(std::vector<std::uint8_t>& out);
[[nodiscard]] bool RestoreMemCardSnapshot(std::span<const std::uint8_t> data);

} // namespace psx
