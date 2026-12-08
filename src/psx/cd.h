#pragma once

#include "psx/disc_source.h"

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

    using CallbackFn = void (*)(unsigned char intr, unsigned char* result);
    using RaiseEventFn = void (*)(std::uint32_t desc, std::uint32_t spec);
    using FlushSpuFn = void (*)();

    void SetXaDecoder(XaDecoder* xa) noexcept { m_xa = xa; }

    void SetEventSink(RaiseEventFn raise_event) noexcept { m_raise_event = raise_event; }

    void SetSpuFlushSink(FlushSpuFn flush_spu) noexcept { m_flush_spu = flush_spu; }

    void Reset();
    void AttachDisc(DiscSource& source);

    [[nodiscard]] DiscSource* AttachedDisc() const noexcept { return m_source; }

    void RouteCodeBytes(std::uint32_t begin, std::uint32_t end) noexcept
    {
        m_code_begin = begin;
        m_code_end = end;
    }

    [[nodiscard]] std::uint32_t CodeBegin() const noexcept { return m_code_begin; }

    [[nodiscard]] std::uint32_t CodeEnd() const noexcept { return m_code_end; }

    void SetFastCdLoad(bool enabled) noexcept { m_fast_cd_load = enabled; }

    [[nodiscard]] bool FastCdLoadEnabled() const noexcept { return m_fast_cd_load; }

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
    int ControlWrite(std::uint8_t command, const std::uint8_t* param, std::uint8_t* result);
    int Sync(std::uint8_t* result) const;
    int Ready(std::uint8_t* result) const;
    int GetSector(void* destination, int words);
    int ReadSectors(int sectors, std::uint32_t* buffer, int mode) const;
    int ReadSync(std::uint8_t* result) const;
    int SetVolume(const CdAtvVolume& volume) const;
    void DeliverSectors();

    [[nodiscard]] bool IsReading() const noexcept { return m_reading; }

    [[nodiscard]] bool CaptureSnapshot(std::vector<std::uint8_t>& out) const;
    [[nodiscard]] bool RestoreSnapshot(std::span<const std::uint8_t> data);

    [[nodiscard]] static std::uint32_t PosToLba(const CdLocation& pos) noexcept;

private:
    void CacheResult(const std::uint8_t* result, std::size_t size, int interrupt);
    void CopyLastResult(std::uint8_t* result, std::size_t size) const;
    void StatusResult(std::uint8_t* result, int interrupt);
    [[nodiscard]] bool IsAdpcm() const noexcept;
    [[nodiscard]] bool PassesFilter() const noexcept;
    void FlushAudioBuffers() const;
    void StartReading();
    void StopReading();
    void SeekToPosition();
    void GetLocLResult(std::uint8_t* result);
    bool LoadSector();
    bool StepSector();
    int ApplyParamCommand(std::uint8_t raw_command, const std::uint8_t* param,
                          std::uint8_t* result);
    void DeliverFastSectors();

    DiscSource* m_source = nullptr;
    XaDecoder* m_xa = nullptr;
    RaiseEventFn m_raise_event = nullptr;
    FlushSpuFn m_flush_spu = nullptr;

    std::uint32_t m_code_begin = 0;
    std::uint32_t m_code_end = 0;

    std::array<std::uint8_t, kRawSectorSize> m_raw{};
    std::array<std::uint8_t, kResultBytes> m_last_result{};
    std::size_t m_last_result_size = 0;
    int m_last_interrupt = 2; // CdlComplete
    std::uint32_t m_lba = 0;
    unsigned m_getsector_calls = 0;
    std::uint8_t m_filter_file = 0;
    std::uint8_t m_filter_channel = 0;
    std::uint64_t m_budget_num = 0;
    bool m_reading = false;
    bool m_valid = false;
    bool m_has_header = false;
    bool m_consumed = false;
    bool m_fast_cd_load = false;

    CdLocation m_pos{};
    std::uint8_t m_mode = 0;
    std::uint8_t m_com = 0;
    int m_status = 0;
    int m_status1 = 0;
    int m_cbread = 0;
    CallbackFn m_cbsync = nullptr;
    CallbackFn m_cbready = nullptr;
};

bool AttachDisc(DiscSource& source);

DiscSource* AttachedDisc();

void RouteCodeBytes(std::uint32_t begin, std::uint32_t end);

void DeliverCdSectors();

void SetFastCdLoad(bool enabled);

[[nodiscard]] bool FastCdLoadEnabled();

[[nodiscard]] bool CaptureCdSnapshot(std::vector<std::uint8_t>& out);

[[nodiscard]] bool RestoreCdSnapshot(std::span<const std::uint8_t> data);

} // namespace psx
