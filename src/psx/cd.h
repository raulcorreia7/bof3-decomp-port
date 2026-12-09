#pragma once

#include "psx/disc.h"
#include "psx/event_sink.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace psx
{
class XaDecoder;

struct CdLocation
{
    std::uint8_t minute = 2;
    std::uint8_t second = 0;
    std::uint8_t sector = 0;
    std::uint8_t track = 0;
};

struct CdAtvVolume
{
    std::uint8_t left_to_left = 128;
    std::uint8_t left_to_right = 0;
    std::uint8_t right_to_right = 128;
    std::uint8_t right_to_left = 0;
};

class CdDrive
{
public:
    static constexpr std::size_t kResultBytes = 8U;
    static constexpr std::size_t kFastLoadSectorsPerFrame = 22U;

    using CallbackFn = void (*)(unsigned char intr, unsigned char* result);
    using FlushSpuFn = void (*)();

    void SetXaDecoder(XaDecoder* xa) noexcept { m_xa = xa; }

    void SetEventSink(IEventSink* sink) noexcept { m_event_sink = sink; }

    void SetSpuFlushSink(FlushSpuFn flush_spu) noexcept { m_flush_spu = flush_spu; }

    void Reset();
    void AttachDisc(IDiscSource& source);

    [[nodiscard]] IDiscSource* AttachedDisc() const noexcept { return m_source; }

    void SetFastLoad(bool enabled) noexcept { m_fast_load = enabled; }

    [[nodiscard]] bool FastLoadEnabled() const noexcept { return m_fast_load; }

    void SetSyncCallback(CallbackFn cb) noexcept { m_cbsync = cb; }

    void SetReadyCallback(CallbackFn cb) noexcept { m_cbready = cb; }

    [[nodiscard]] CallbackFn SyncCallback() const noexcept { return m_cbsync; }

    [[nodiscard]] CallbackFn ReadyCallback() const noexcept { return m_cbready; }

    void SetPos(const CdLocation& pos) noexcept { m_pos = pos; }

    [[nodiscard]] CdLocation Pos() const noexcept { return m_pos; }

    void SetMode(std::uint8_t mode) noexcept { m_mode = mode; }

    [[nodiscard]] std::uint8_t Mode() const noexcept { return m_mode; }

    [[nodiscard]] std::uint8_t Command() const noexcept { return m_com; }

    void SetStatus(int status) noexcept { m_status = status; }

    [[nodiscard]] int Status() const noexcept { return m_status; }

    void SetStatus1(int status1) noexcept { m_status1 = status1; }

    [[nodiscard]] int Status1() const noexcept { return m_status1; }

    void SetCbRead(int cbread) noexcept { m_cbread = cbread; }

    [[nodiscard]] int CbRead() const noexcept { return m_cbread; }

    void InitInterrupts() noexcept;
    int ExecuteCommand(std::uint8_t raw_command, const std::uint8_t* param, std::uint8_t* result);
    int ControlWrite(std::uint8_t command, const std::uint8_t* param, std::uint8_t* result,
                     bool async_ack = false);
    int Sync(std::uint8_t* result) const;
    int Ready(std::uint8_t* result) const;
    int GetSector(void* destination, int words);
    int ReadSectors(int sectors, std::uint32_t* buffer, int mode);
    int ReadSync(std::uint8_t* result) const;
    int SetVolume(const CdAtvVolume& volume) const;
    void DeliverSectors(std::size_t fast_cap = kFastLoadSectorsPerFrame, bool is_pal = false);

    [[nodiscard]] bool IsReading() const noexcept { return m_reading || m_read_remaining > 0; }

    [[nodiscard]] std::uint32_t HeadLba() const noexcept { return m_head_lba; }

    void SetHeadLba(std::uint32_t lba) noexcept { m_head_lba = lba; }

    [[nodiscard]] bool MotorRunning() const noexcept { return m_motor; }

    [[nodiscard]] std::uint64_t PendingCommandCycles() const noexcept
    {
        return m_pending_cmd_cycles;
    }

    void CompletePendingCommandNow();

    [[nodiscard]] std::uint64_t ReadDelayCycles() const noexcept { return m_read_delay_cycles; }

    [[nodiscard]] static std::uint64_t SeekCycles(std::uint32_t from_lba,
                                                  std::uint32_t to_lba) noexcept;

    [[nodiscard]] static std::uint64_t CyclesPerVBlank(bool is_pal = false) noexcept;
    [[nodiscard]] static std::uint64_t SectorCycles(bool double_speed) noexcept;
    [[nodiscard]] static std::uint64_t ReadStartOverheadCycles() noexcept;
    [[nodiscard]] static std::uint64_t PauseCycles(bool double_speed) noexcept;

    [[nodiscard]] static std::size_t SnapshotSize() noexcept;
    [[nodiscard]] bool CaptureSnapshot(std::vector<std::uint8_t>& out) const;
    [[nodiscard]] bool RestoreSnapshot(std::span<const std::uint8_t> data);

    [[nodiscard]] static std::uint32_t PosToLba(const CdLocation& pos) noexcept;

private:
    void CacheResult(const std::uint8_t* result, std::size_t size, int interrupt);
    void CopyLastResult(std::uint8_t* result, std::size_t size) const;
    void StatusResult(std::uint8_t* result, int interrupt);
    [[nodiscard]] std::uint64_t CurrentSectorCycles() const noexcept;
    [[nodiscard]] std::uint8_t BuildStatusByte() const noexcept;
    [[nodiscard]] bool IsAdpcm() const noexcept;
    [[nodiscard]] bool PassesFilter() const noexcept;
    void FlushAudioBuffers() const;
    void CancelPendingCommand() noexcept;
    void SchedulePendingCommand(std::uint8_t command, std::uint64_t delay_cycles,
                                const std::uint8_t* result_bytes, std::size_t result_size);
    void CompletePendingCommand();
    [[nodiscard]] std::uint64_t ComputeReadStartupDelay(std::uint32_t target_lba,
                                                        bool is_2x) const noexcept;
    [[nodiscard]] bool DrainReadDelay(std::uint64_t& cycles, std::uint32_t target_lba) noexcept;
    void FinishOrSchedule(std::uint8_t raw_command, std::uint64_t delay_cycles,
                          std::uint8_t* result);
    int ExecuteSeekCommand(std::uint8_t raw_command, std::uint8_t* result);
    int ExecuteDelayedCommand(std::uint8_t raw_command, std::uint8_t* result);
    void StartReading();
    void StopReading();
    void SeekToPosition();
    void GetLocLResult(std::uint8_t* result);
    bool LoadSector();
    bool StepSector();
    void AdvanceAsyncRead(std::uint64_t cycles);
    int ApplyParamCommand(std::uint8_t raw_command, const std::uint8_t* param,
                          std::uint8_t* result);
    void RestoreSnapshotFlags(std::uint8_t flags, std::uint32_t sync_cb_guest,
                              std::uint32_t ready_cb_guest, std::uint32_t read_buffer_guest);
    void DeliverFastSectors(std::size_t fast_cap);

    IDiscSource* m_source = nullptr;
    XaDecoder* m_xa = nullptr;
    IEventSink* m_event_sink = nullptr;
    FlushSpuFn m_flush_spu = nullptr;

    std::array<std::uint8_t, kRawSectorSize> m_raw{};
    std::array<std::uint8_t, kResultBytes> m_last_result{};
    std::array<std::uint8_t, kResultBytes> m_pending_result{};
    std::size_t m_last_result_size = 0;
    std::size_t m_pending_result_size = 0;
    int m_last_interrupt = 2; // CdlComplete
    std::uint32_t m_lba = 0;
    std::uint32_t m_head_lba = 0;
    unsigned m_getsector_calls = 0;
    std::uint8_t m_filter_file = 0;
    std::uint8_t m_filter_channel = 0;
    std::uint64_t m_cycle_budget = 0;
    std::uint64_t m_pending_cmd_cycles = 0;
    std::uint64_t m_read_delay_cycles = 0;
    std::uint8_t m_pending_cmd = 0;
    bool m_pending_has_result = false;
    bool m_motor = true;
    bool m_last_speed_2x = true;
    bool m_reading = false;
    bool m_valid = false;
    bool m_has_header = false;
    bool m_consumed = false;
    bool m_fast_load = false;

    std::uint8_t* m_read_buffer = nullptr;
    std::uint32_t m_read_lba = 0;
    int m_read_remaining = 0;
    std::size_t m_read_written = 0;
    std::size_t m_read_sector_size = 0;
    std::size_t m_read_sector_offset = 0;

    CdLocation m_pos{};
    std::uint8_t m_mode = 0;
    std::uint8_t m_com = 0;
    int m_status = 0x02;
    int m_status1 = 0;
    int m_cbread = 0;
    CallbackFn m_cbsync = nullptr;
    CallbackFn m_cbready = nullptr;
};

bool AttachDisc(IDiscSource& source);

IDiscSource* AttachedDisc();

void DeliverCdSectors();

void SetFastCdLoad(bool enabled);

[[nodiscard]] bool IsFastCdLoadEnabled();

[[nodiscard]] bool CaptureCdSnapshot(std::vector<std::uint8_t>& out);

[[nodiscard]] bool RestoreCdSnapshot(std::span<const std::uint8_t> data);

} // namespace psx
