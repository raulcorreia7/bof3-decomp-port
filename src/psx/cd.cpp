#include "psx/cd.h"

#include "psx/address_space.h"
#include "psx/cd_xa.h"
#include "psx/console.h"
#include "psx/disc.h"
#include "psx/event_sink.h"
#include "psx/kernel.h"
#include "psx/psyq/_backend.h"
#include "psx/psyq/libcd.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    void PsxBackend_KernelRaise(unsigned int desc, unsigned int spec);
    void PsxBackend_SpuWrite(unsigned int reg_offset, unsigned short value);
    unsigned short PsxBackend_SpuRead(unsigned int reg_offset);
    void PsxBackend_SpuFlushCdRing(void);

    constexpr std::size_t kPsyqCommandNameSlots = 32;
    constexpr std::size_t kPsyqInterruptNameSlots = 8;

    CdlCB CD_cbsync;
    CdlCB CD_cbready;
    int CD_cbread;
    int CD_debug;
    int CD_status;
    int CD_status1;
    int CD_nopen;
    CdlLOC CD_pos = {2, 0, 0, 0};
    std::uint8_t CD_mode;
    std::uint8_t CD_com;
    int DS_active;
    char* CD_comstr[kPsyqCommandNameSlots];
    char* CD_intstr[kPsyqInterruptNameSlots];
}

// NOLINTEND(readability-identifier-naming)

namespace psx
{
namespace
{
constexpr std::uint32_t kWordBytes = 4U;
constexpr std::uint32_t kDecimalBase = 10;
constexpr unsigned kBcdHighShift = 4U;
constexpr std::uint32_t kBcdLowMask = 0x0FU;
constexpr std::uint32_t kLeadInFrames = 150;
constexpr std::uint32_t kFramesPerSecond = 75;
constexpr std::uint32_t kSecondsPerMinute = 60;

constexpr std::uint32_t kHwCdRom = 0xF0000003U;
constexpr std::uint32_t kEvSpTrap = 0x1000U;
constexpr std::uint32_t kSpuMainVolumeLeft = 0x180U;
constexpr std::uint32_t kSpuMainVolumeRight = 0x182U;
constexpr std::uint32_t kSpuMainVolumeCurrentLeft = 0x1B8U;
constexpr std::uint32_t kSpuMainVolumeCurrentRight = 0x1BAU;
constexpr std::uint32_t kSpuControl = 0x1AAU;
constexpr std::uint32_t kSpuCdVolumeLeft = 0x1B0U;
constexpr std::uint32_t kSpuCdVolumeRight = 0x1B2U;
constexpr std::uint16_t kSpuUnityVolume = 0x3FFFU;
constexpr std::uint16_t kSpuControlOn = 0xC001U;

constexpr int kNoIntr = 0;
constexpr int kDataReady = 1;
constexpr int kComplete = 2;
constexpr int kStatError = 0x01;
constexpr int kStatStandby = 0x02;
constexpr int kStatRead = 0x20;
constexpr int kStatSeek = 0x40;
constexpr int kParamMissingError = -2;

constexpr std::uint8_t kModeSpeed = 0x80;
constexpr std::uint8_t kModeRt = 0x40;
constexpr std::uint8_t kModeFilter = 0x08;
constexpr std::uint8_t kModeSize1 = 0x20;
constexpr std::uint8_t kModeSize0 = 0x10;
constexpr std::uint8_t kSubmodeAudio = 0x04;
constexpr std::uint8_t kSubmodeRealtime = 0x40;
constexpr std::size_t kFileOffset = 16;
constexpr std::size_t kChannelOffset = 17;
constexpr std::size_t kSubmodeOffset = 18;
constexpr std::size_t kAddressOffset = 12;
constexpr std::size_t kUserOffset = 24;
constexpr std::size_t kHeaderGetSize = 12;
constexpr std::size_t kStatusResultBytes = 4;

// PS1 hardware CD-ROM drive timings in R3000A CPU cycles (33.8688 MHz, PSX-SPX
// "CDROM - Response Timings" / KSM-440ACM drive specs).
constexpr std::uint64_t kCpuHz = 33'868'800ULL;
// NTSC progressive 263 lines * 3413 video cycles / 53,693,175 Hz * 33,868,800 Hz.
constexpr std::uint64_t kCyclesPerVBlankNtsc = 566'193ULL;
// PAL progressive 314 lines * 3406 video cycles / 53,203,425 Hz * 33,868,800 Hz.
constexpr std::uint64_t kCyclesPerVBlankPal = 680'829ULL;
constexpr std::uint64_t kSectorCycles1x = kCpuHz / 75ULL; // 451,584 cycles (13.33 ms)
constexpr std::uint64_t kSectorCycles2x = kCpuHz / 150ULL; // 225,792 cycles (6.67 ms)
constexpr std::uint64_t kMaxBudgetSectors = 16ULL;
constexpr std::uint64_t kFirstResponseCycles = 0xC4E1ULL; // ~1.49 ms INT3 ACK
constexpr std::uint64_t kSeekMinCycles = 0x10000ULL; // ~1.94 ms zero-distance settle
constexpr std::uint64_t kSeekBaseCycles = 677'376ULL; // 20 ms track jump base
constexpr std::uint64_t kSeekFullStrokeCycles = 15'240'960ULL; // 450 ms full-disc stroke
constexpr std::uint64_t kDiscSectors = 333'000ULL; // 74 min disc capacity
constexpr std::uint64_t kSpinUpCycles = kCpuHz; // 1.0 s spindle spin-up
constexpr std::uint64_t kSpeedSwitchCycles = 5'080'320ULL; // 150 ms 1x<->2x speed switch
constexpr std::uint64_t kPauseCycles1x = 0x21181CULL; // ~64.0 ms pause from 1x read
constexpr std::uint64_t kPauseCycles2x = 0x10BD93ULL; // ~32.4 ms pause from 2x read
constexpr std::uint64_t kPauseIdleCycles = 0x1DF2ULL; // ~0.23 ms pause while idle
constexpr std::uint64_t kStopSpinningCycles = 13'863'626ULL; // ~409 ms spindle stop
constexpr std::uint64_t kStopIdleCycles = 0x18A6ULL; // ~0.19 ms stop while stopped
constexpr std::uint64_t kInitCycles = 0x40000ULL; // ~7.7 ms CdlReset warm init
constexpr std::uint64_t kReadStartCycles = 0x30000ULL; // ~5.8 ms read/play lock-on
constexpr std::size_t kSectorUserSize = 2048;
constexpr std::size_t kSectorRawUserSize = 2328;
constexpr std::size_t kSectorWholeSize = 2340;
constexpr std::uint8_t kDefaultAtvVolume = 128;
constexpr std::uint8_t kMode2Form = 2;
constexpr std::size_t kLocModeOffset = 3;
constexpr std::size_t kLocSubFileOffset = 4;
constexpr std::size_t kLocSubChannelOffset = 5;

enum class CdCommand : std::uint8_t
{
    Nop = 0x01,
    SetLoc = 0x02,
    ReadN = 0x06,
    Standby = 0x07,
    Stop = 0x08,
    Pause = 0x09,
    Reset = 0x0A,
    Mute = 0x0B,
    Demute = 0x0C,
    SetFilter = 0x0D,
    SetMode = 0x0E,
    GetLocL = 0x10,
    SeekL = 0x15,
    SeekP = 0x16,
    ReadS = 0x1B,
};

std::uint8_t ToBcd(std::uint32_t value) noexcept
{
    return static_cast<std::uint8_t>(((value / kDecimalBase) << kBcdHighShift) |
                                     (value % kDecimalBase));
}

std::uint32_t FromBcd(std::uint8_t bcd) noexcept
{
    return (static_cast<std::uint32_t>(bcd >> kBcdHighShift) * kDecimalBase) +
           static_cast<std::uint32_t>(bcd & kBcdLowMask);
}

struct CdSnapshotPod
{
    std::array<std::uint8_t, kRawSectorSize> raw{};
    std::array<std::uint8_t, CdDrive::kResultBytes> last_result{};
    std::array<std::uint8_t, CdDrive::kResultBytes> pending_result{};
    std::uint32_t last_result_size = 0;
    std::uint32_t pending_result_size = 0;
    std::int32_t last_interrupt = kComplete;
    std::uint32_t lba = 0;
    std::uint32_t head_lba = 0;
    std::uint32_t getsector_calls = 0;
    std::uint64_t cycle_budget = 0;
    std::uint64_t pending_cmd_cycles = 0;
    std::uint64_t read_delay_cycles = 0;
    std::int32_t cd_status = 0;
    std::int32_t cd_status1 = 0;
    std::int32_t cd_cbread = 0;
    CdLocation cd_pos{};
    std::uint8_t cd_mode = 0;
    std::uint8_t cd_com = 0;
    std::uint8_t pending_cmd = 0;
    std::uint8_t filter_file = 0;
    std::uint8_t filter_channel = 0;
    std::uint8_t flags = 0;
    std::uint16_t pad = 0;
    std::uint32_t sync_cb_guest = 0;
    std::uint32_t ready_cb_guest = 0;
    std::uint32_t read_buffer_guest = 0;
    std::uint32_t read_lba = 0;
    std::int32_t read_remaining = 0;
    std::uint32_t read_written = 0;
    std::uint32_t read_sector_size = 0;
    std::uint32_t read_sector_offset = 0;
};

constexpr std::uint8_t kCdFlagReading = 0x01U;
constexpr std::uint8_t kCdFlagValid = 0x02U;
constexpr std::uint8_t kCdFlagHasHeader = 0x04U;
constexpr std::uint8_t kCdFlagConsumed = 0x08U;
constexpr std::uint8_t kCdFlagMotor = 0x10U;
constexpr std::uint8_t kCdFlagLastSpeed2x = 0x20U;
constexpr std::uint8_t kCdFlagPendingHasResult = 0x40U;

void SyncFromPsyqGlobals(CdDrive& drive) noexcept
{
    drive.SetSyncCallback(CD_cbsync);
    drive.SetReadyCallback(CD_cbready);
    drive.SetCbRead(CD_cbread);
    drive.SetStatus(CD_status);
    drive.SetStatus1(CD_status1);
    drive.SetPos(CdLocation{
        .minute = CD_pos.minute,
        .second = CD_pos.second,
        .sector = CD_pos.sector,
        .track = CD_pos.track,
    });
    drive.SetMode(CD_mode);
}

void SyncToPsyqGlobals(const CdDrive& drive) noexcept
{
    CD_cbsync = drive.SyncCallback();
    CD_cbready = drive.ReadyCallback();
    CD_cbread = drive.CbRead();
    CD_status = drive.Status();
    CD_status1 = drive.Status1();
    const CdLocation pos = drive.Pos();
    CD_pos = CdlLOC{pos.minute, pos.second, pos.sector, pos.track};
    CD_mode = drive.Mode();
    CD_com = drive.Command();
}

class CKernelCdEventSink final : public IEventSink
{
public:
    void Raise(std::uint32_t desc, std::uint32_t spec) override
    {
        PsxBackend_KernelRaise(desc, spec);
    }
};

CKernelCdEventSink s_cd_kernel_events;

void FlushSpuCdRingShim()
{
    PsxBackend_SpuFlushCdRing();
}

CdDrive& ActiveCd()
{
    Console* console = ActiveConsole();
    console->cd.SetXaDecoder(&console->xa);
    return console->cd;
}

} // namespace

std::uint32_t CdDrive::PosToLba(const CdLocation& pos) noexcept
{
    const std::uint32_t minute = FromBcd(pos.minute);
    const std::uint32_t second = FromBcd(pos.second);
    const std::uint32_t sector = FromBcd(pos.sector);
    const std::uint32_t frames =
        (((minute * kSecondsPerMinute) + second) * kFramesPerSecond) + sector;
    return frames >= kLeadInFrames ? (frames - kLeadInFrames) : 0U;
}

void CdDrive::Reset()
{
    IDiscSource* saved_source = m_source;
    XaDecoder* saved_xa = m_xa;
    IEventSink* const saved_sink = m_event_sink;
    const FlushSpuFn saved_flush = m_flush_spu;
    const bool saved_fast = m_fast_load;
    *this = CdDrive{};
    m_source = saved_source;
    m_xa = saved_xa;
    m_event_sink = saved_sink;
    m_flush_spu = saved_flush;
    m_fast_load = saved_fast;
}

std::uint64_t CdDrive::SeekCycles(std::uint32_t from_lba, std::uint32_t to_lba) noexcept
{
    const std::uint64_t delta = from_lba > to_lba ? static_cast<std::uint64_t>(from_lba - to_lba)
                                                  : static_cast<std::uint64_t>(to_lba - from_lba);
    if (delta == 0U)
    {
        return kSeekMinCycles;
    }
    const std::uint64_t clamped = std::min(delta, kDiscSectors);
    return kSeekBaseCycles + ((clamped * kSeekFullStrokeCycles) / kDiscSectors);
}

std::uint64_t CdDrive::CyclesPerVBlank(bool is_pal) noexcept
{
    return is_pal ? kCyclesPerVBlankPal : kCyclesPerVBlankNtsc;
}

std::uint64_t CdDrive::SectorCycles(bool double_speed) noexcept
{
    return double_speed ? kSectorCycles2x : kSectorCycles1x;
}

std::uint64_t CdDrive::ReadStartOverheadCycles() noexcept
{
    return kFirstResponseCycles + kReadStartCycles;
}

std::uint64_t CdDrive::PauseCycles(bool double_speed) noexcept
{
    return kFirstResponseCycles + (double_speed ? kPauseCycles2x : kPauseCycles1x);
}

void CdDrive::CompletePendingCommandNow()
{
    if (m_pending_cmd_cycles > 0U)
    {
        CompletePendingCommand();
    }
}

std::uint64_t CdDrive::CurrentSectorCycles() const noexcept
{
    return (m_mode & kModeSpeed) != 0U ? kSectorCycles2x : kSectorCycles1x;
}

std::uint8_t CdDrive::BuildStatusByte() const noexcept
{
    int stat = m_motor ? kStatStandby : 0;
    if (m_reading || m_read_remaining > 0)
    {
        stat |= kStatRead;
    }
    if (m_pending_cmd_cycles > 0U &&
        (m_pending_cmd == static_cast<std::uint8_t>(CdCommand::SeekL) ||
         m_pending_cmd == static_cast<std::uint8_t>(CdCommand::SeekP)))
    {
        stat |= kStatSeek;
    }
    stat |= (m_status & kStatError);
    return static_cast<std::uint8_t>(stat);
}

void CdDrive::AttachDisc(IDiscSource& source)
{
    m_source = &source;
    m_has_header = false;
    m_valid = false;
    m_reading = false;
    m_read_remaining = 0;
    m_read_delay_cycles = 0;
    m_cycle_budget = 0;
    CancelPendingCommand();
    m_head_lba = 0;
    m_motor = true;
    m_last_speed_2x = true;
    m_status = kStatStandby;
}

void CdDrive::InitInterrupts() noexcept
{
    m_cbready = nullptr;
    m_cbsync = nullptr;
    m_status1 = 0;
    m_status = 0;
}

void CdDrive::CacheResult(const std::uint8_t* result, std::size_t size, int interrupt)
{
    m_last_result.fill(0);
    size = std::min(size, m_last_result.size());
    std::memcpy(m_last_result.data(), result, size);
    m_last_result_size = size;
    m_last_interrupt = interrupt;
}

void CdDrive::CopyLastResult(std::uint8_t* result, std::size_t size) const
{
    if (result != nullptr)
    {
        std::memcpy(result, m_last_result.data(), std::min(size, m_last_result.size()));
    }
}

void CdDrive::StatusResult(std::uint8_t* result, int interrupt)
{
    std::array<std::uint8_t, kResultBytes> status{};
    status[0] = static_cast<std::uint8_t>(m_status);
    CacheResult(status.data(), kStatusResultBytes, interrupt);
    if (result != nullptr)
    {
        std::memcpy(result, status.data(), kStatusResultBytes);
    }
}

bool CdDrive::IsAdpcm() const noexcept
{
    const std::uint8_t submode = m_raw[kSubmodeOffset];
    return (m_mode & kModeRt) != 0 && (submode & kSubmodeAudio) != 0 &&
           (submode & kSubmodeRealtime) != 0;
}

bool CdDrive::PassesFilter() const noexcept
{
    return (m_mode & kModeFilter) == 0 ||
           (m_raw[kFileOffset] == m_filter_file && m_raw[kChannelOffset] == m_filter_channel);
}

void CdDrive::FlushAudioBuffers() const
{
    if (m_xa != nullptr)
    {
        m_xa->Reset();
    }
    if (m_flush_spu != nullptr)
    {
        m_flush_spu();
    }
}

void CdDrive::CancelPendingCommand() noexcept
{
    m_pending_cmd_cycles = 0;
    m_pending_cmd = 0;
    m_pending_has_result = false;
    m_pending_result_size = 0;
    m_status &= ~kStatSeek;
}

void CdDrive::SchedulePendingCommand(std::uint8_t command, std::uint64_t delay_cycles,
                                     const std::uint8_t* result_bytes, std::size_t result_size)
{
    m_pending_cmd = command;
    m_pending_cmd_cycles = delay_cycles;
    m_pending_result.fill(0);
    if (result_bytes != nullptr && result_size > 0U)
    {
        const std::size_t clamped = std::min(result_size, m_pending_result.size());
        std::memcpy(m_pending_result.data(), result_bytes, clamped);
        m_pending_result_size = clamped;
        m_pending_has_result = true;
    }
    else
    {
        m_pending_result_size = 0;
        m_pending_has_result = false;
    }
    m_last_interrupt = kNoIntr;
}

void CdDrive::CompletePendingCommand()
{
    const auto cmd = static_cast<CdCommand>(m_pending_cmd);
    const bool has_result = m_pending_has_result;
    const std::array<std::uint8_t, kResultBytes> saved = m_pending_result;
    const std::size_t saved_size = m_pending_result_size;
    CancelPendingCommand();

    if (cmd == CdCommand::SeekL || cmd == CdCommand::SeekP)
    {
        m_head_lba = m_lba;
    }
    m_status = BuildStatusByte();
    if (has_result)
    {
        CacheResult(saved.data(), saved_size, kComplete);
    }
    else
    {
        StatusResult(nullptr, kComplete);
    }
    if (m_cbsync != nullptr)
    {
        m_cbsync(static_cast<unsigned char>(m_last_interrupt), m_last_result.data());
    }
    if (m_event_sink != nullptr)
    {
        m_event_sink->Raise(kHwCdRom, kEvSpTrap);
    }
}

std::uint64_t CdDrive::ComputeReadStartupDelay(std::uint32_t target_lba, bool is_2x) const noexcept
{
    std::uint64_t delay = kFirstResponseCycles + kReadStartCycles;
    if (!m_motor)
    {
        delay += kSpinUpCycles;
    }
    if (target_lba != m_head_lba)
    {
        delay += SeekCycles(m_head_lba, target_lba);
    }
    if (is_2x != m_last_speed_2x)
    {
        delay += kSpeedSwitchCycles;
    }
    return delay;
}

bool CdDrive::DrainReadDelay(std::uint64_t& cycles, std::uint32_t target_lba) noexcept
{
    if (m_read_delay_cycles == 0U)
    {
        return true;
    }
    if (cycles < m_read_delay_cycles)
    {
        m_read_delay_cycles -= cycles;
        return false;
    }
    cycles -= m_read_delay_cycles;
    m_read_delay_cycles = 0;
    m_head_lba = target_lba;
    return true;
}

void CdDrive::FinishOrSchedule(std::uint8_t raw_command, std::uint64_t delay_cycles,
                               std::uint8_t* result)
{
    const bool bypass_latency = m_fast_load && (m_mode & kModeRt) == 0U;
    if (bypass_latency)
    {
        m_status = BuildStatusByte();
        StatusResult(result, kComplete);
        return;
    }
    SchedulePendingCommand(raw_command, delay_cycles, nullptr, 0U);
    m_status = BuildStatusByte();
    StatusResult(result, kNoIntr);
}

void CdDrive::StartReading()
{
    CancelPendingCommand();
    m_read_remaining = 0;
    const std::uint32_t target_lba = PosToLba(m_pos);
    const bool is_2x = (m_mode & kModeSpeed) != 0U;
    const bool bypass = m_fast_load && (m_mode & kModeRt) == 0U;
    const std::uint64_t delay = bypass ? 0ULL : ComputeReadStartupDelay(target_lba, is_2x);
    m_motor = true;
    m_last_speed_2x = is_2x;
    m_lba = target_lba;
    if (delay == 0U)
    {
        m_head_lba = target_lba;
    }
    m_read_delay_cycles = delay;
    m_cycle_budget = 0;
    m_valid = false;
    m_consumed = false;
    m_getsector_calls = 0;
    m_reading = true;
    m_status = BuildStatusByte();
    if ((m_mode & kModeRt) != 0)
    {
        FlushAudioBuffers();
    }
}

void CdDrive::StopReading()
{
    m_reading = false;
    m_read_remaining = 0;
    m_valid = false;
    m_consumed = false;
    m_cycle_budget = 0;
    m_read_delay_cycles = 0;
    m_status = BuildStatusByte();
    FlushAudioBuffers();
}

void CdDrive::SeekToPosition()
{
    m_reading = false;
    m_read_remaining = 0;
    m_valid = false;
    m_consumed = false;
    m_getsector_calls = 0;
    m_cycle_budget = 0;
    m_read_delay_cycles = 0;
    m_lba = PosToLba(m_pos);
    m_has_header = m_source != nullptr && m_source->ReadSector(m_lba, m_raw.data());
}

void CdDrive::GetLocLResult(std::uint8_t* result)
{
    std::array<std::uint8_t, kResultBytes> loc{};
    if (m_has_header)
    {
        std::memcpy(loc.data(), m_raw.data() + kAddressOffset, kResultBytes);
    }
    else
    {
        const std::uint32_t frames = m_lba + kLeadInFrames;
        loc[0] = ToBcd(frames / (kSecondsPerMinute * kFramesPerSecond));
        loc[1] = ToBcd((frames / kFramesPerSecond) % kSecondsPerMinute);
        loc[2] = ToBcd(frames % kFramesPerSecond);
        loc[kLocModeOffset] = kMode2Form;
        loc[kLocSubFileOffset] = m_filter_file;
        loc[kLocSubChannelOffset] = m_filter_channel;
    }
    CacheResult(loc.data(), kResultBytes, kComplete);
    if (result != nullptr)
    {
        std::memcpy(result, loc.data(), kResultBytes);
    }
}

bool CdDrive::LoadSector()
{
    if (m_source == nullptr || !m_source->ReadSector(m_lba, m_raw.data()))
    {
        return false;
    }
    m_valid = true;
    m_has_header = true;
    m_consumed = false;
    m_getsector_calls = 0;
    return true;
}

bool CdDrive::StepSector()
{
    if (!m_valid && !LoadSector())
    {
        m_status |= kStatError;
        m_cycle_budget = 0;
        return false;
    }
    m_cycle_budget -= CurrentSectorCycles();
    if (IsAdpcm())
    {
        if (PassesFilter() && m_xa != nullptr)
        {
            m_xa->DecodeSector(m_raw.data());
        }
        m_valid = false;
        ++m_lba;
        m_head_lba = m_lba;
        return true;
    }
    const bool rt_stream = (m_mode & kModeRt) != 0U;
    if (m_cbready != nullptr)
    {
        std::array<std::uint8_t, kResultBytes> result{};
        result[0] = BuildStatusByte();
        m_cbready(static_cast<unsigned char>(kDataReady), result.data());
        if (!m_consumed && m_getsector_calls == 0U && !rt_stream)
        {
            return false;
        }
    }
    else if (!rt_stream)
    {
        m_cycle_budget = 0;
        return false;
    }
    m_valid = false;
    m_consumed = false;
    m_getsector_calls = 0;
    ++m_lba;
    m_head_lba = m_lba;
    return true;
}

int CdDrive::ApplyParamCommand(std::uint8_t raw_command, const std::uint8_t* param,
                               std::uint8_t* result)
{
    if (param == nullptr)
    {
        return kParamMissingError;
    }
    CancelPendingCommand();
    const auto command = static_cast<CdCommand>(raw_command);
    if (command == CdCommand::SetLoc)
    {
        std::memcpy(&m_pos, param, sizeof(m_pos));
    }
    else if (command == CdCommand::SetFilter)
    {
        m_filter_file = param[0];
        m_filter_channel = param[1];
    }
    else if (command == CdCommand::SetMode)
    {
        m_mode = *param;
    }
    m_status = BuildStatusByte();
    StatusResult(result, kComplete);
    return 0;
}

int CdDrive::ExecuteSeekCommand(std::uint8_t raw_command, std::uint8_t* result)
{
    const bool is_2x = (m_mode & kModeSpeed) != 0U;
    const bool was_motor = m_motor;
    CancelPendingCommand();
    SeekToPosition();
    m_motor = true;
    std::uint64_t delay = kFirstResponseCycles + SeekCycles(m_head_lba, m_lba);
    delay += was_motor ? 0ULL : kSpinUpCycles;
    if (is_2x != m_last_speed_2x)
    {
        delay += kSpeedSwitchCycles;
        m_last_speed_2x = is_2x;
    }
    if (m_fast_load && (m_mode & kModeRt) == 0U)
    {
        m_head_lba = m_lba;
    }
    FinishOrSchedule(raw_command, delay, result);
    return 0;
}

int CdDrive::ExecuteDelayedCommand(std::uint8_t raw_command, std::uint8_t* result)
{
    const auto command = static_cast<CdCommand>(raw_command);
    const bool is_2x = (m_mode & kModeSpeed) != 0U;
    const bool was_motor = m_motor;
    const bool was_reading = m_reading || m_read_remaining > 0;
    CancelPendingCommand();

    const std::uint64_t active_pause = is_2x ? kPauseCycles2x : kPauseCycles1x;
    std::uint64_t delay = kFirstResponseCycles;
    switch (command)
    {
    case CdCommand::Stop:
        StopReading();
        m_motor = false;
        m_last_speed_2x = false;
        delay += was_motor ? kStopSpinningCycles : kStopIdleCycles;
        break;
    case CdCommand::Pause:
        StopReading();
        delay += was_reading ? active_pause : kPauseIdleCycles;
        break;
    case CdCommand::Reset:
        StopReading();
        m_mode = kModeSize1;
        m_motor = true;
        delay += kInitCycles + (was_motor ? 0ULL : kSpinUpCycles);
        break;
    case CdCommand::Standby:
        m_motor = true;
        delay += was_motor ? kPauseIdleCycles : kSpinUpCycles;
        break;
    default:
        break;
    }
    FinishOrSchedule(raw_command, delay, result);
    return 0;
}

int CdDrive::ExecuteCommand(std::uint8_t raw_command, const std::uint8_t* param,
                            std::uint8_t* result)
{
    m_com = raw_command;
    const auto command = static_cast<CdCommand>(raw_command);
    switch (command)
    {
    case CdCommand::SetLoc:
    case CdCommand::SetFilter:
    case CdCommand::SetMode:
        return ApplyParamCommand(raw_command, param, result);
    case CdCommand::ReadN:
    case CdCommand::ReadS:
        StartReading();
        StatusResult(result, kComplete);
        return 0;
    case CdCommand::Stop:
    case CdCommand::Pause:
    case CdCommand::Reset:
    case CdCommand::Standby:
        return ExecuteDelayedCommand(raw_command, result);
    case CdCommand::SeekL:
    case CdCommand::SeekP:
        return ExecuteSeekCommand(raw_command, result);
    case CdCommand::Mute:
    case CdCommand::Demute:
        CancelPendingCommand();
        if (m_xa != nullptr)
        {
            m_xa->SetMute(command == CdCommand::Mute);
        }
        m_status = BuildStatusByte();
        StatusResult(result, kComplete);
        return 0;
    case CdCommand::GetLocL:
        CancelPendingCommand();
        GetLocLResult(result);
        return 0;
    case CdCommand::Nop:
        CancelPendingCommand();
        m_status = BuildStatusByte();
        StatusResult(result, kComplete);
        return 0;
    }
    std::fprintf(stderr, "psx: CD command 0x%02X is not served\n", raw_command);
    CancelPendingCommand();
    m_status = BuildStatusByte();
    StatusResult(result, kComplete);
    return 0;
}

int CdDrive::ControlWrite(std::uint8_t command, const std::uint8_t* param, std::uint8_t* result,
                          bool async_ack)
{
    const int status = ExecuteCommand(command, param, result);
    if (status != 0)
    {
        return status;
    }
    if (m_pending_cmd_cycles > 0U)
    {
        // Two-response command: INT3 ACK has been returned; INT2 (CdlComplete) will fire after
        // the modelled mechanical/controller latency elapses in DeliverSectors().
        return 0;
    }
    if (async_ack && (!m_fast_load || (m_mode & kModeRt) != 0U))
    {
        SchedulePendingCommand(command, kFirstResponseCycles, m_last_result.data(),
                               m_last_result_size);
        return 0;
    }
    if (m_cbsync != nullptr)
    {
        m_cbsync(static_cast<unsigned char>(m_last_interrupt), m_last_result.data());
    }
    if (m_event_sink != nullptr)
    {
        m_event_sink->Raise(kHwCdRom, kEvSpTrap);
    }
    return 0;
}

int CdDrive::Sync(std::uint8_t* result) const
{
    CopyLastResult(result, m_last_result_size);
    return m_last_interrupt;
}

int CdDrive::Ready(std::uint8_t* result) const
{
    if (!m_reading || !m_valid)
    {
        return kNoIntr;
    }
    if (result != nullptr)
    {
        result[0] = static_cast<std::uint8_t>(m_status);
    }
    return kDataReady;
}

int CdDrive::GetSector(void* destination, int words)
{
    const std::size_t bytes = static_cast<std::size_t>(words) * kWordBytes;
    if (!m_valid || destination == nullptr)
    {
        return -1;
    }
    const std::size_t offset = m_getsector_calls == 0 ? kHeaderGetSize : kUserOffset;
    if (offset + bytes > m_raw.size())
    {
        return -1;
    }
    std::memcpy(destination, m_raw.data() + offset, bytes);
    ++m_getsector_calls;
    if (offset == kUserOffset)
    {
        m_consumed = true;
    }
    return 0;
}

int CdDrive::ReadSectors(int sectors, std::uint32_t* buffer, int mode)
{
    if (sectors <= 0 || buffer == nullptr || m_source == nullptr)
    {
        return 0;
    }
    const auto bits = static_cast<std::uint8_t>(mode & (kModeSize0 | kModeSize1));
    std::size_t size = kSectorUserSize;
    std::size_t offset = kUserOffset;
    if (bits == kModeSize1)
    {
        size = kSectorWholeSize;
        offset = kAddressOffset;
    }
    else if (bits != 0)
    {
        size = kSectorRawUserSize;
    }
    CancelPendingCommand();
    m_reading = false;
    m_mode = static_cast<std::uint8_t>(mode);
    const std::uint32_t lba = PosToLba(m_pos);
    const bool is_2x = (m_mode & kModeSpeed) != 0U;
    const std::uint64_t delay = m_fast_load ? 0ULL : ComputeReadStartupDelay(lba, is_2x);
    m_motor = true;
    m_last_speed_2x = is_2x;
    m_read_buffer = reinterpret_cast<std::uint8_t*>(buffer);
    m_read_lba = lba;
    m_read_remaining = sectors;
    m_read_written = 0;
    m_read_sector_size = size;
    m_read_sector_offset = offset;
    m_read_delay_cycles = delay;
    m_cycle_budget = 0;
    if (m_fast_load)
    {
        AdvanceAsyncRead(static_cast<std::uint64_t>(sectors) * CurrentSectorCycles());
    }
    m_status = BuildStatusByte();
    return 1;
}

int CdDrive::ReadSync(std::uint8_t* result) const
{
    CopyLastResult(result, m_last_result.size());
    return m_read_remaining;
}

int CdDrive::SetVolume(const CdAtvVolume& volume) const
{
    if (m_xa != nullptr)
    {
        m_xa->SetVolume({.left_to_left = volume.left_to_left,
                         .left_to_right = volume.left_to_right,
                         .right_to_right = volume.right_to_right,
                         .right_to_left = volume.right_to_left});
    }
    return 0;
}

void CdDrive::AdvanceAsyncRead(std::uint64_t cycles)
{
    if (m_read_remaining <= 0 || m_source == nullptr || m_read_buffer == nullptr)
    {
        m_read_remaining = 0;
        return;
    }
    if (!DrainReadDelay(cycles, m_read_lba))
    {
        return;
    }
    const std::uint64_t sector_cycles = CurrentSectorCycles();
    const std::uint64_t max_budget =
        m_fast_load ? (static_cast<std::uint64_t>(m_read_remaining) * sector_cycles)
                    : (kMaxBudgetSectors * sector_cycles);
    m_cycle_budget = std::min(m_cycle_budget + cycles, max_budget);
    std::array<std::uint8_t, kRawSectorSize> scratch{};
    while (m_read_remaining > 0 && m_cycle_budget >= sector_cycles)
    {
        m_cycle_budget -= sector_cycles;
        const std::span<const std::uint8_t> view = m_source->SectorView(m_read_lba, scratch);
        if (view.empty())
        {
            m_read_remaining = 0;
            m_status |= kStatError;
            break;
        }
        std::memcpy(m_read_buffer + (m_read_written * m_read_sector_size),
                    view.data() + m_read_sector_offset, m_read_sector_size);
        ++m_read_lba;
        m_head_lba = m_read_lba;
        ++m_read_written;
        --m_read_remaining;
    }
    if (m_read_remaining == 0)
    {
        m_cycle_budget = 0;
        m_read_buffer = nullptr;
        m_status = BuildStatusByte();
        StatusResult(nullptr, kComplete);
    }
}

void CdDrive::DeliverFastSectors(std::size_t fast_cap)
{
    const std::uint64_t sector_cycles = CurrentSectorCycles();
    for (std::size_t i = 0; i < fast_cap && m_reading && (m_mode & kModeRt) == 0U; ++i)
    {
        m_cycle_budget = sector_cycles;
        if (!StepSector())
        {
            return;
        }
    }
    m_cycle_budget = 0;
}

void CdDrive::DeliverSectors(std::size_t fast_cap, bool is_pal)
{
    std::uint64_t cycles = CyclesPerVBlank(is_pal);
    if (m_pending_cmd_cycles > 0U)
    {
        if (cycles < m_pending_cmd_cycles)
        {
            m_pending_cmd_cycles -= cycles;
            return;
        }
        cycles -= m_pending_cmd_cycles;
        CompletePendingCommand();
    }
    if (m_read_remaining > 0)
    {
        AdvanceAsyncRead(cycles);
        return;
    }
    if (!m_reading)
    {
        m_cycle_budget = 0;
        m_read_delay_cycles = 0;
        return;
    }
    if (m_fast_load && (m_mode & kModeRt) == 0U)
    {
        DeliverFastSectors(fast_cap);
        return;
    }
    if (!DrainReadDelay(cycles, m_lba))
    {
        return;
    }
    const std::uint64_t sector_cycles = CurrentSectorCycles();
    m_cycle_budget = std::min(m_cycle_budget + cycles, kMaxBudgetSectors * sector_cycles);
    while (m_cycle_budget >= sector_cycles && m_reading && StepSector())
    {
    }
    if (!m_reading)
    {
        m_cycle_budget = 0;
        m_read_delay_cycles = 0;
    }
}

std::size_t CdDrive::SnapshotSize() noexcept
{
    return sizeof(CdSnapshotPod);
}

bool CdDrive::CaptureSnapshot(std::vector<std::uint8_t>& out) const
{
    CdSnapshotPod pod{};
    pod.raw = m_raw;
    pod.last_result = m_last_result;
    pod.pending_result = m_pending_result;
    pod.last_result_size = static_cast<std::uint32_t>(m_last_result_size);
    pod.pending_result_size = static_cast<std::uint32_t>(m_pending_result_size);
    pod.last_interrupt = static_cast<std::int32_t>(m_last_interrupt);
    pod.lba = m_lba;
    pod.head_lba = m_head_lba;
    pod.getsector_calls = m_getsector_calls;
    pod.cycle_budget = m_cycle_budget;
    pod.pending_cmd_cycles = m_pending_cmd_cycles;
    pod.read_delay_cycles = m_read_delay_cycles;
    pod.cd_status = static_cast<std::int32_t>(m_status);
    pod.cd_status1 = static_cast<std::int32_t>(m_status1);
    pod.cd_cbread = static_cast<std::int32_t>(m_cbread);
    pod.cd_pos = m_pos;
    pod.cd_mode = m_mode;
    pod.cd_com = m_com;
    pod.pending_cmd = m_pending_cmd;
    pod.filter_file = m_filter_file;
    pod.filter_channel = m_filter_channel;
    pod.flags = static_cast<std::uint8_t>(
        (m_reading ? kCdFlagReading : 0U) | (m_valid ? kCdFlagValid : 0U) |
        (m_has_header ? kCdFlagHasHeader : 0U) | (m_consumed ? kCdFlagConsumed : 0U) |
        (m_motor ? kCdFlagMotor : 0U) | (m_last_speed_2x ? kCdFlagLastSpeed2x : 0U) |
        (m_pending_has_result ? kCdFlagPendingHasResult : 0U));
    pod.sync_cb_guest = PackableGuestAddress(
        reinterpret_cast<const void*>(reinterpret_cast<std::uintptr_t>(m_cbsync)));
    pod.ready_cb_guest = PackableGuestAddress(
        reinterpret_cast<const void*>(reinterpret_cast<std::uintptr_t>(m_cbready)));
    pod.read_buffer_guest = PackableGuestAddress(m_read_buffer);
    pod.read_lba = m_read_lba;
    pod.read_remaining = static_cast<std::int32_t>(m_read_remaining);
    pod.read_written = static_cast<std::uint32_t>(m_read_written);
    pod.read_sector_size = static_cast<std::uint32_t>(m_read_sector_size);
    pod.read_sector_offset = static_cast<std::uint32_t>(m_read_sector_offset);
    out.clear();
    out.resize(sizeof(pod));
    std::memcpy(out.data(), &pod, sizeof(pod));
    return true;
}

void CdDrive::RestoreSnapshotFlags(std::uint8_t flags, std::uint32_t sync_cb_guest,
                                   std::uint32_t ready_cb_guest, std::uint32_t read_buffer_guest)
{
    m_reading = (flags & kCdFlagReading) != 0U;
    m_valid = (flags & kCdFlagValid) != 0U;
    m_has_header = (flags & kCdFlagHasHeader) != 0U;
    m_consumed = (flags & kCdFlagConsumed) != 0U;
    m_motor = (flags & kCdFlagMotor) != 0U;
    m_last_speed_2x = (flags & kCdFlagLastSpeed2x) != 0U;
    m_pending_has_result = (flags & kCdFlagPendingHasResult) != 0U;
    const auto restore_cb = [](std::uint32_t guest) -> CallbackFn
    {
        return guest != 0U ? reinterpret_cast<CallbackFn>(
                                 reinterpret_cast<std::uintptr_t>(HostPointer(guest)))
                           : nullptr;
    };
    m_cbsync = restore_cb(sync_cb_guest);
    m_cbready = restore_cb(ready_cb_guest);
    m_read_buffer = read_buffer_guest != 0U
                        ? static_cast<std::uint8_t*>(HostPointer(read_buffer_guest))
                        : nullptr;
}

bool CdDrive::RestoreSnapshot(std::span<const std::uint8_t> data)
{
    if (data.size() != sizeof(CdSnapshotPod))
    {
        return false;
    }
    CdSnapshotPod pod{};
    std::memcpy(&pod, data.data(), sizeof(pod));
    m_raw = pod.raw;
    m_last_result = pod.last_result;
    m_pending_result = pod.pending_result;
    m_last_result_size = std::min<std::size_t>(pod.last_result_size, kResultBytes);
    m_pending_result_size = std::min<std::size_t>(pod.pending_result_size, kResultBytes);
    m_last_interrupt = static_cast<int>(pod.last_interrupt);
    m_lba = pod.lba;
    m_head_lba = pod.head_lba;
    m_getsector_calls = pod.getsector_calls;
    m_cycle_budget = pod.cycle_budget;
    m_pending_cmd_cycles = pod.pending_cmd_cycles;
    m_read_delay_cycles = pod.read_delay_cycles;
    m_status = static_cast<int>(pod.cd_status);
    m_status1 = static_cast<int>(pod.cd_status1);
    m_cbread = static_cast<int>(pod.cd_cbread);
    m_pos = pod.cd_pos;
    m_mode = pod.cd_mode;
    m_com = pod.cd_com;
    m_pending_cmd = pod.pending_cmd;
    m_filter_file = pod.filter_file;
    m_filter_channel = pod.filter_channel;
    RestoreSnapshotFlags(pod.flags, pod.sync_cb_guest, pod.ready_cb_guest, pod.read_buffer_guest);
    m_read_lba = pod.read_lba;
    m_read_remaining = static_cast<int>(pod.read_remaining);
    m_read_written = pod.read_written;
    m_read_sector_size = pod.read_sector_size;
    m_read_sector_offset = pod.read_sector_offset;
    FlushAudioBuffers();
    return true;
}

bool AttachDisc(IDiscSource& source)
{
    CdDrive& drive = ActiveCd();
    drive.SetEventSink(&s_cd_kernel_events);
    drive.SetSpuFlushSink(&FlushSpuCdRingShim);
    drive.AttachDisc(source);
    return true;
}

IDiscSource* AttachedDisc()
{
    return ActiveCd().AttachedDisc();
}

void DeliverCdSectors()
{
    CdDrive& drive = ActiveCd();
    SyncFromPsyqGlobals(drive);
    const std::size_t fast_cap =
        (drive.FastLoadEnabled() && ActiveConsole()->events.PendingVBlanks() <= 1)
            ? CdDrive::kFastLoadSectorsPerFrame
            : 0U;
    drive.DeliverSectors(fast_cap);
    SyncToPsyqGlobals(drive);
}

void SetFastCdLoad(bool enabled)
{
    ActiveCd().SetFastLoad(enabled);
}

bool IsFastCdLoadEnabled()
{
    return ActiveCd().FastLoadEnabled();
}

bool CaptureCdSnapshot(std::vector<std::uint8_t>& out)
{
    CdDrive& drive = ActiveCd();
    SyncFromPsyqGlobals(drive);
    return drive.CaptureSnapshot(out);
}

bool RestoreCdSnapshot(std::span<const std::uint8_t> data)
{
    CdDrive& drive = ActiveCd();
    drive.SetSpuFlushSink(&FlushSpuCdRingShim);
    if (!drive.RestoreSnapshot(data))
    {
        return false;
    }
    SyncToPsyqGlobals(drive);
    return true;
}

void YieldOneVBlank()
{
    psx::EventKernel& events = psx::ActiveConsole()->events;
    events.SetPendingVBlanks(1);
    events.SetLastYieldMode(0);
    psx::YieldAtVSync();
}

} // namespace psx

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    int CdGetSector(void* madr, int size)
    {
        return psx::ActiveCd().GetSector(madr, size) == 0 ? 1 : 0;
    }

    CdlFILE* CdSearchFile(CdlFILE* fp, char* name)
    {
        psx::IDiscSource* source = psx::AttachedDisc();
        const auto file = source != nullptr ? source->Find(name) : std::nullopt;
        if (!file)
        {
            return nullptr;
        }
        const std::uint32_t frames = file->lba + psx::kLeadInFrames;
        fp->pos = {psx::ToBcd(frames / (psx::kSecondsPerMinute * psx::kFramesPerSecond)),
                   psx::ToBcd(frames / psx::kFramesPerSecond % psx::kSecondsPerMinute),
                   psx::ToBcd(frames % psx::kFramesPerSecond), 0};
        fp->size = file->size;
        const std::string_view src_name = (name != nullptr) ? std::string_view(name) : "";
        const std::size_t copy_len = std::min(src_name.size(), sizeof(fp->name) - 1U);
        std::ranges::copy_n(src_name.data(), static_cast<std::ptrdiff_t>(copy_len), fp->name);
        fp->name[copy_len] = '\0';
        return fp;
    }

    int CD_sync(int mode, std::uint8_t* result)
    {
        psx::CdDrive& drive = psx::ActiveCd();
        if (mode == 0)
        {
            while (drive.Sync(result) == psx::kNoIntr)
            {
                if (drive.PendingCommandCycles() == 0U)
                {
                    break;
                }
                if (psx::IsInGameFiber() &&
                    drive.PendingCommandCycles() >= psx::kCyclesPerVBlankNtsc)
                {
                    psx::YieldOneVBlank();
                }
                else
                {
                    psx::SyncFromPsyqGlobals(drive);
                    drive.CompletePendingCommandNow();
                    psx::SyncToPsyqGlobals(drive);
                }
            }
        }
        return drive.Sync(result);
    }

    int CD_ready(int mode, std::uint8_t* result)
    {
        (void)mode;
        psx::CdDrive& drive = psx::ActiveCd();
        psx::SyncFromPsyqGlobals(drive);
        return drive.Ready(result);
    }

    int CD_cw(std::uint8_t command, std::uint8_t* param, std::uint8_t* result, std::int32_t timeout)
    {
        psx::CdDrive& drive = psx::ActiveCd();
        drive.SetEventSink(&psx::s_cd_kernel_events);
        drive.SetSpuFlushSink(&psx::FlushSpuCdRingShim);
        psx::SyncFromPsyqGlobals(drive);
        const int status = drive.ControlWrite(command, param, result, timeout != 0);
        psx::SyncToPsyqGlobals(drive);
        return status;
    }

    int CD_getsector(void* destination, int words)
    {
        return psx::ActiveCd().GetSector(destination, words);
    }

    int CD_getsector2(void* destination, int words)
    {
        (void)destination;
        (void)words;
        return 0;
    }

    int CD_datasync(int mode)
    {
        (void)mode;
        return 0;
    }

    void CD_flush(void) {}

    void CD_initintr(void)
    {
        psx::CdDrive& drive = psx::ActiveCd();
        drive.InitInterrupts();
        psx::SyncToPsyqGlobals(drive);
    }

    int CD_vol(CdlATV* volume)
    {
        return psx::ActiveCd().SetVolume({.left_to_left = volume->val0,
                                          .left_to_right = volume->val1,
                                          .right_to_right = volume->val2,
                                          .right_to_left = volume->val3});
    }

    int CD_initvol(void)
    {
        CdlATV volume = {psx::kDefaultAtvVolume, 0, psx::kDefaultAtvVolume, 0};
        if (PsxBackend_SpuRead(psx::kSpuMainVolumeCurrentLeft) == 0 &&
            PsxBackend_SpuRead(psx::kSpuMainVolumeCurrentRight) == 0)
        {
            PsxBackend_SpuWrite(psx::kSpuMainVolumeLeft, psx::kSpuUnityVolume);
            PsxBackend_SpuWrite(psx::kSpuMainVolumeRight, psx::kSpuUnityVolume);
        }
        PsxBackend_SpuWrite(psx::kSpuCdVolumeLeft, psx::kSpuUnityVolume);
        PsxBackend_SpuWrite(psx::kSpuCdVolumeRight, psx::kSpuUnityVolume);
        PsxBackend_SpuWrite(psx::kSpuControl, psx::kSpuControlOn);
        return CD_vol(&volume);
    }

    int CD_init(void)
    {
        CD_com = 0;
        CD_mode = 0;
        CD_initintr();
        psx::ActiveConsole()->events.ResetCallback();
        CD_cw(static_cast<std::uint8_t>(psx::CdCommand::Nop), nullptr, nullptr, 0);
        if (CD_cw(static_cast<std::uint8_t>(psx::CdCommand::Reset), nullptr, nullptr, 0) != 0)
        {
            return -1;
        }
        if (CD_sync(0, nullptr) != psx::kComplete)
        {
            return -1;
        }
        if (CD_cw(static_cast<std::uint8_t>(psx::CdCommand::Demute), nullptr, nullptr, 0) != 0)
        {
            return -1;
        }
        return CD_sync(0, nullptr) == psx::kComplete ? 0 : -1;
    }

    int CdInit(void)
    {
        return CD_init() == 0 && CD_initvol() == 0 ? 1 : 0;
    }

    int CdReading(void)
    {
        return psx::ActiveCd().IsReading() ? 1 : 0;
    }

    void ExecCd(void) {}

    int CdRead(int sectors, std::uint32_t* buffer, int mode)
    {
        psx::CdDrive& drive = psx::ActiveCd();
        psx::SyncFromPsyqGlobals(drive);
        const int status = drive.ReadSectors(sectors, buffer, mode);
        psx::SyncToPsyqGlobals(drive);
        return status;
    }

    int CdReadSync(int mode, std::uint8_t* result)
    {
        psx::CdDrive& drive = psx::ActiveCd();
        if (mode == 0)
        {
            while (drive.ReadSync(result) > 0)
            {
                if (psx::IsInGameFiber())
                {
                    psx::YieldOneVBlank();
                }
                else
                {
                    psx::DeliverCdSectors();
                }
            }
        }
        return drive.ReadSync(result);
    }
}
// NOLINTEND(readability-identifier-naming)
