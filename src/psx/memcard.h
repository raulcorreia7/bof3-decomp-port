#pragma once

#include "psx/event_sink.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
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
inline constexpr int kMemCardPortCount = 2;
inline constexpr int kMemCardReadFrameVBlanks = 1;
inline constexpr int kMemCardWriteFrameVBlanks = 2;
inline constexpr int kMemCardInfoVBlanks = 2;
inline constexpr int kMemCardLoadFrames = 16;
inline constexpr int kMemCardFormatFrames = 37;

enum class CardReadStatus : std::uint8_t
{
    Ok,
    Missing,
    Error,
};

class ICardStore
{
public:
    virtual ~ICardStore() = default;

    virtual void EnsureReady() {}

    [[nodiscard]] virtual CardReadStatus Read(int port, std::vector<std::uint8_t>& out) = 0;
    virtual bool Write(int port, std::span<const std::uint8_t> data) = 0;
};

class CDiskCardStore final : public ICardStore
{
public:
    CDiskCardStore() = default;

    explicit CDiskCardStore(std::filesystem::path save_dir) : m_save_dir(std::move(save_dir)) {}

    void SetSaveDir(std::filesystem::path save_dir) { m_save_dir = std::move(save_dir); }

    void SetCardName(int port, std::string_view name);
    void SetCardPath(int port, std::filesystem::path path);

    [[nodiscard]] bool Active() const noexcept
    {
        return !m_save_dir.empty() || !m_card_paths[0].empty() || !m_card_paths[1].empty();
    }

    [[nodiscard]] std::filesystem::path CardPath(int port) const;

    void EnsureReady() override;
    [[nodiscard]] CardReadStatus Read(int port, std::vector<std::uint8_t>& out) override;
    bool Write(int port, std::span<const std::uint8_t> data) override;

private:
    std::filesystem::path m_save_dir;
    std::array<std::string, kMemCardPortCount> m_card_names{"card1.mcr", "card2.mcr"};
    std::array<std::filesystem::path, kMemCardPortCount> m_card_paths{};
};

class CMemoryCardStore final : public ICardStore
{
public:
    [[nodiscard]] CardReadStatus Read(int port, std::vector<std::uint8_t>& out) override;
    bool Write(int port, std::span<const std::uint8_t> data) override;

    void SetRaw(int port, std::vector<std::uint8_t> bytes);
    [[nodiscard]] const std::optional<std::vector<std::uint8_t>>& Raw(int port) const noexcept;
    [[nodiscard]] int WriteCount(int port) const noexcept;

private:
    std::array<std::optional<std::vector<std::uint8_t>>, kMemCardPortCount> m_cards{};
    std::array<int, kMemCardPortCount> m_write_counts{};
};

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

    void Configure(const std::filesystem::path& save_dir);
    void SetStore(ICardStore* store);
    void SetCardName(int port, std::string_view name);
    void SetCardPath(int port, const std::filesystem::path& path);
    void ReloadCard(int port);

    void SetEventSink(IEventSink* sink) noexcept { m_event_sink = sink; }

    [[nodiscard]] std::uint64_t PacedVBlanks() const noexcept { return m_paced_vblanks; }

    void ResetPacedVBlanks() noexcept { m_paced_vblanks = 0; }

    void Reset();
    void BuInit();

    [[nodiscard]] std::span<const std::uint8_t> Data(int port);

    std::int32_t CardInfo(std::int32_t chan);
    std::int32_t CardLoad(std::int32_t chan);

    [[nodiscard]] std::uint32_t LastChan() const noexcept
    {
        return static_cast<std::uint32_t>(m_last_chan);
    }

    std::int32_t ReadSector(std::int32_t chan, std::int32_t block, std::uint8_t* buf);
    std::int32_t WriteSector(std::int32_t chan, std::int32_t block, const std::uint8_t* buf);
    std::int32_t WriteSectorVerified(std::int32_t chan, std::int32_t block, std::uint8_t* buf);

    bool FirstFile(const char* dir_path, MemCardDirEntry& out_entry);
    bool NextFile(MemCardDirEntry& out_entry);
    std::int32_t Erase(const char* path);
    std::int32_t Format(const char* fs);

    int Open(const char* devname, int flag);
    std::int32_t Read(int fd, void* buf, std::size_t count);
    std::int32_t Write(int fd, const void* buf, std::size_t count);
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

    bool PersistCard(int port);
    bool TryLoadCardFromStore(int port, CardImage& card, bool& card_exists) const;
    void EnsureCardLoaded(int port);
    OpenFile* LookupFd(int fd);
    int AllocFdSlot(int port, int first_slot, std::uint32_t size, int flags);
    void RaiseEvent(std::uint32_t desc, std::uint32_t spec) const;
    void PaceVBlanks(int vblanks);
    std::int32_t RaiseCardOp(std::uint32_t sw_desc, std::int32_t chan, int vblanks);
    std::int32_t TransferCardSector(std::int32_t chan, std::int32_t block, std::uint8_t* buf,
                                    bool is_write);
    bool AdvanceSearch(MemCardDirEntry& out_entry);
    int CreateCardFile(CardImage& card, int port, int existing_slot, std::string_view name,
                       int flag);
    std::int32_t TransferCardFd(int fd, void* buf, std::size_t count, bool is_write);

    CDiskCardStore m_disk_store;
    ICardStore* m_store = nullptr;
    std::array<CardImage, kPortCount> m_cards{};
    std::array<OpenFile, kMaxOpenFiles> m_files{};
    SearchState m_search{};
    std::int32_t m_last_chan = 0;
    std::uint64_t m_paced_vblanks = 0;
    IEventSink* m_event_sink = nullptr;
};

std::filesystem::path ResolveSaveDir(const std::filesystem::path& settings_dir, bool headless);

void ConfigureMemCards(const std::filesystem::path& save_dir);

void SetMemCardStore(ICardStore* store);

void SetMemCardName(int port, std::string_view name);
void SetMemCardPath(int port, const std::filesystem::path& path);

void ReloadMemCard(int port);

void SetMemCardEventSink(IEventSink* sink);

void ResetMemCards();

std::span<const std::uint8_t> MemCardData(int port);

[[nodiscard]] std::uint64_t MemCardPacedVBlanks() noexcept;
void ResetMemCardPacedVBlanks() noexcept;

std::uint8_t MemCardFrameChecksum(std::span<const std::uint8_t, kMemCardFrameSize> frame);

[[nodiscard]] bool IsMemCardImage(std::span<const std::uint8_t> card) noexcept;
void FormatBlankMemCard(std::vector<std::uint8_t>& card);
[[nodiscard]] bool IsMemCardSlotOccupied(std::span<const std::uint8_t> card, int slot) noexcept;
[[nodiscard]] std::string ReadMemCardSlotFilename(std::span<const std::uint8_t> card, int slot);
void WriteMemCardSlotEntry(std::span<std::uint8_t> card, int slot, std::string_view filename);

[[nodiscard]] bool CaptureMemCardSnapshot(std::vector<std::uint8_t>& out);
[[nodiscard]] bool RestoreMemCardSnapshot(std::span<const std::uint8_t> data);

}
