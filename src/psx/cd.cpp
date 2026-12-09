#include "psx/cd.h"

#include "psx/address_space.h"
#include "psx/cd_xa.h"
#include "psx/console.h"
#include "psx/disc.h"
#include "psx/event_sink.h"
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
    std::uint8_t CD_status;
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
constexpr int kStatRead = 0x20;
constexpr int kStatError = 0x01;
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
constexpr std::uint64_t kVSyncRateNum = 60000;
constexpr std::uint64_t kVSyncRateDen = 1001;
constexpr std::uint64_t kSingleSpeedSectors = 75;
constexpr std::uint64_t kDoubleSpeedSectors = 150;
constexpr std::uint64_t kMaxBudgetNum = 16 * kVSyncRateNum;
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

constexpr std::size_t kCdSnapPadBytes = 3U;

struct CdSnapshotPod
{
    std::array<std::uint8_t, kRawSectorSize> raw{};
    std::array<std::uint8_t, CdDrive::kResultBytes> last_result{};
    std::uint32_t last_result_size = 0;
    std::int32_t last_interrupt = kComplete;
    std::uint32_t lba = 0;
    std::uint32_t getsector_calls = 0;
    std::uint64_t budget_num = 0;
    std::int32_t cd_status = 0;
    std::int32_t cd_status1 = 0;
    std::int32_t cd_cbread = 0;
    CdLocation cd_pos{};
    std::uint8_t cd_mode = 0;
    std::uint8_t cd_com = 0;
    std::uint8_t filter_file = 0;
    std::uint8_t filter_channel = 0;
    std::uint8_t flags = 0;
    std::array<std::uint8_t, kCdSnapPadBytes> pad{};
    std::uint32_t sync_cb_guest = 0;
    std::uint32_t ready_cb_guest = 0;
};

constexpr std::uint8_t kCdFlagReading = 0x01U;
constexpr std::uint8_t kCdFlagValid = 0x02U;
constexpr std::uint8_t kCdFlagHasHeader = 0x04U;
constexpr std::uint8_t kCdFlagConsumed = 0x08U;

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
    CD_status = static_cast<std::uint8_t>(drive.Status());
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

void CdDrive::AttachDisc(IDiscSource& source)
{
    m_source = &source;
    m_has_header = false;
    m_valid = false;
    m_reading = false;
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

void CdDrive::StartReading()
{
    m_lba = PosToLba(m_pos);
    m_valid = false;
    m_consumed = false;
    m_getsector_calls = 0;
    m_reading = true;
    m_status |= kStatRead;
    if ((m_mode & kModeRt) != 0)
    {
        FlushAudioBuffers();
    }
}

void CdDrive::StopReading()
{
    m_reading = false;
    m_valid = false;
    m_consumed = false;
    m_budget_num = 0;
    m_status &= ~kStatRead;
    FlushAudioBuffers();
}

void CdDrive::SeekToPosition()
{
    m_reading = false;
    m_valid = false;
    m_consumed = false;
    m_getsector_calls = 0;
    m_budget_num = 0;
    m_status &= ~kStatRead;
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
        m_budget_num = 0;
        return false;
    }
    m_budget_num -= kVSyncRateNum;
    if (IsAdpcm())
    {
        if (PassesFilter() && m_xa != nullptr)
        {
            m_xa->DecodeSector(m_raw.data());
        }
        m_valid = false;
        ++m_lba;
        return true;
    }
    const bool rt_stream = (m_mode & kModeRt) != 0U;
    if (m_cbready != nullptr)
    {
        std::array<std::uint8_t, kResultBytes> result{};
        result[0] = static_cast<std::uint8_t>(m_status);
        m_cbready(static_cast<unsigned char>(kDataReady), result.data());
        if (!m_consumed && m_getsector_calls == 0U && !rt_stream)
        {
            return false;
        }
    }
    else if (!rt_stream)
    {
        m_budget_num = 0;
        return false;
    }
    m_valid = false;
    m_consumed = false;
    m_getsector_calls = 0;
    ++m_lba;
    return true;
}

int CdDrive::ApplyParamCommand(std::uint8_t raw_command, const std::uint8_t* param,
                               std::uint8_t* result)
{
    if (param == nullptr)
    {
        return kParamMissingError;
    }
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
    StatusResult(result, kComplete);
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
        StopReading();
        StatusResult(result, kComplete);
        return 0;
    case CdCommand::Mute:
    case CdCommand::Demute:
        if (m_xa != nullptr)
        {
            m_xa->SetMute(command == CdCommand::Mute);
        }
        StatusResult(result, kComplete);
        return 0;
    case CdCommand::GetLocL:
        GetLocLResult(result);
        return 0;
    case CdCommand::SeekL:
    case CdCommand::SeekP:
        SeekToPosition();
        StatusResult(result, kComplete);
        return 0;
    case CdCommand::Nop:
    case CdCommand::Standby:
        StatusResult(result, kComplete);
        return 0;
    }
    std::fprintf(stderr, "psx: CD command 0x%02X is not served\n", raw_command);
    StatusResult(result, kComplete);
    return 0;
}

int CdDrive::ControlWrite(std::uint8_t command, const std::uint8_t* param, std::uint8_t* result)
{
    const int status = ExecuteCommand(command, param, result);
    if (status == 0 && m_cbsync != nullptr)
    {
        m_cbsync(static_cast<unsigned char>(m_last_interrupt), m_last_result.data());
    }
    if (m_event_sink != nullptr)
    {
        m_event_sink->Raise(kHwCdRom, kEvSpTrap);
    }
    return status;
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

int CdDrive::ReadSectors(int sectors, std::uint32_t* buffer, int mode) const
{
    if (sectors <= 0 || m_source == nullptr)
    {
        return 0;
    }
    std::size_t size = kSectorUserSize;
    std::size_t offset = kUserOffset;
    const auto bits = static_cast<std::uint8_t>(mode & (kModeSize0 | kModeSize1));
    if (bits == kModeSize1)
    {
        size = kSectorWholeSize;
        offset = kAddressOffset;
    }
    else if (bits != 0)
    {
        size = kSectorRawUserSize;
    }
    const std::uint32_t lba = PosToLba(m_pos);
    auto* out = reinterpret_cast<std::uint8_t*>(buffer);
    std::array<std::uint8_t, kRawSectorSize> scratch{};
    for (int i = 0; i < sectors; ++i)
    {
        const std::span<const std::uint8_t> view =
            m_source->SectorView(lba + static_cast<std::uint32_t>(i), scratch);
        if (view.empty())
        {
            break;
        }
        std::memcpy(out + (static_cast<std::size_t>(i) * size), view.data() + offset, size);
    }
    return 1;
}

int CdDrive::ReadSync(std::uint8_t* result) const
{
    CopyLastResult(result, m_last_result.size());
    return 0;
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

void CdDrive::DeliverFastSectors(std::size_t fast_cap)
{
    for (std::size_t i = 0; i < fast_cap && m_reading && (m_mode & kModeRt) == 0U; ++i)
    {
        m_budget_num = kVSyncRateNum;
        if (!StepSector())
        {
            return;
        }
    }
    m_budget_num = 0;
}

void CdDrive::DeliverSectors(std::size_t fast_cap)
{
    if (m_fast_load && m_reading && (m_mode & kModeRt) == 0U)
    {
        DeliverFastSectors(fast_cap);
        return;
    }
    const std::uint64_t rate =
        (m_mode & kModeSpeed) != 0 ? kDoubleSpeedSectors : kSingleSpeedSectors;
    m_budget_num = std::min(m_budget_num + (rate * kVSyncRateDen), kMaxBudgetNum);
    while (m_budget_num >= kVSyncRateNum && m_reading)
    {
        if (!StepSector())
        {
            return;
        }
    }
    if (!m_reading)
    {
        m_budget_num = 0;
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
    pod.last_result_size = static_cast<std::uint32_t>(m_last_result_size);
    pod.last_interrupt = static_cast<std::int32_t>(m_last_interrupt);
    pod.lba = m_lba;
    pod.getsector_calls = m_getsector_calls;
    pod.budget_num = m_budget_num;
    pod.cd_status = static_cast<std::int32_t>(m_status);
    pod.cd_status1 = static_cast<std::int32_t>(m_status1);
    pod.cd_cbread = static_cast<std::int32_t>(m_cbread);
    pod.cd_pos = m_pos;
    pod.cd_mode = m_mode;
    pod.cd_com = m_com;
    pod.filter_file = m_filter_file;
    pod.filter_channel = m_filter_channel;
    pod.flags = static_cast<std::uint8_t>(
        (m_reading ? kCdFlagReading : 0U) | (m_valid ? kCdFlagValid : 0U) |
        (m_has_header ? kCdFlagHasHeader : 0U) | (m_consumed ? kCdFlagConsumed : 0U));
    pod.sync_cb_guest = PackableGuestAddress(
        reinterpret_cast<const void*>(reinterpret_cast<std::uintptr_t>(m_cbsync)));
    pod.ready_cb_guest = PackableGuestAddress(
        reinterpret_cast<const void*>(reinterpret_cast<std::uintptr_t>(m_cbready)));
    out.clear();
    out.resize(sizeof(pod));
    std::memcpy(out.data(), &pod, sizeof(pod));
    return true;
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
    m_last_result_size = std::min<std::size_t>(pod.last_result_size, kResultBytes);
    m_last_interrupt = static_cast<int>(pod.last_interrupt);
    m_lba = pod.lba;
    m_getsector_calls = pod.getsector_calls;
    m_budget_num = pod.budget_num;
    m_status = static_cast<int>(pod.cd_status);
    m_status1 = static_cast<int>(pod.cd_status1);
    m_cbread = static_cast<int>(pod.cd_cbread);
    m_pos = pod.cd_pos;
    m_mode = pod.cd_mode;
    m_com = pod.cd_com;
    m_filter_file = pod.filter_file;
    m_filter_channel = pod.filter_channel;
    m_reading = (pod.flags & kCdFlagReading) != 0U;
    m_valid = (pod.flags & kCdFlagValid) != 0U;
    m_has_header = (pod.flags & kCdFlagHasHeader) != 0U;
    m_consumed = (pod.flags & kCdFlagConsumed) != 0U;
    m_cbsync = pod.sync_cb_guest != 0U
                   ? reinterpret_cast<CallbackFn>(
                         reinterpret_cast<std::uintptr_t>(HostPointer(pod.sync_cb_guest)))
                   : nullptr;
    m_cbready = pod.ready_cb_guest != 0U
                    ? reinterpret_cast<CallbackFn>(
                          reinterpret_cast<std::uintptr_t>(HostPointer(pod.ready_cb_guest)))
                    : nullptr;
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
        (void)mode;
        return psx::ActiveCd().Sync(result);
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
        (void)timeout;
        psx::CdDrive& drive = psx::ActiveCd();
        drive.SetEventSink(&psx::s_cd_kernel_events);
        drive.SetSpuFlushSink(&psx::FlushSpuCdRingShim);
        psx::SyncFromPsyqGlobals(drive);
        const int status = drive.ControlWrite(command, param, result);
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
        if (CD_cw(static_cast<std::uint8_t>(psx::CdCommand::Reset), nullptr, nullptr, 0) != 0 ||
            CD_cw(static_cast<std::uint8_t>(psx::CdCommand::Demute), nullptr, nullptr, 0) != 0)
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
        return drive.ReadSectors(sectors, buffer, mode);
    }

    int CdReadSync(int mode, std::uint8_t* result)
    {
        (void)mode;
        return psx::ActiveCd().ReadSync(result);
    }
}
// NOLINTEND(readability-identifier-naming)
