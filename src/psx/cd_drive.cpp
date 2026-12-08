#include "cd_drive.h"

#include "psx/cd.h"
#include "psx/disc_source.h"
#include "psx/psyq/libcd.h"

#include "cd_xa.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <span>
#include <vector>

namespace
{
constexpr std::size_t kCommandNameSlots = 32;
constexpr std::size_t kInterruptNameSlots = 8;
constexpr std::uint32_t kHwCdRom = 0xF0000003U;
constexpr std::uint32_t kEvSpTrap = 0x1000U;
constexpr std::uint32_t kSpuMainVolumeLeft = 0x180U;
constexpr std::uint32_t kSpuMainVolumeRight = 0x182U;
constexpr std::uint32_t kSpuMainVolumeCurrentLeft = 0x184U;
constexpr std::uint32_t kSpuMainVolumeCurrentRight = 0x186U;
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
constexpr std::size_t kWordBytes = 4;
constexpr std::uint64_t kVSyncRateNum = 60000;
constexpr std::uint64_t kVSyncRateDen = 1001;
constexpr std::uint64_t kSingleSpeedSectors = 75;
constexpr std::uint64_t kDoubleSpeedSectors = 150;
constexpr std::uint64_t kMaxBudgetNum = 16 * kVSyncRateNum;
constexpr std::size_t kFastLoadSectorsPerVBlank = 20U;
constexpr std::size_t kSectorUserSize = 2048;
constexpr std::size_t kSectorRawUserSize = 2328;
constexpr std::size_t kSectorWholeSize = 2340;
constexpr std::size_t kResultBytes = 8;
constexpr std::uint8_t kDefaultAtvVolume = 128;
constexpr std::uint32_t kLeadInFrames = 150;
constexpr std::uint32_t kFramesPerSecond = 75;
constexpr std::uint32_t kSecondsPerMinute = 60;
constexpr std::uint32_t kDecimalBase = 10;
constexpr unsigned kBcdHighShift = 4U;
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

std::uint8_t ToBcd(std::uint32_t value)
{
    return static_cast<std::uint8_t>(((value / kDecimalBase) << kBcdHighShift) |
                                     (value % kDecimalBase));
}

}

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    void ResetCallback(void);
    void Psyz_KernelRaise(unsigned int desc, unsigned int spec);
    void Psyz_SpuWrite(unsigned int reg_offset, unsigned short value);
    unsigned short Psyz_SpuRead(unsigned int reg_offset);
    void Psyz_SpuFlushCdRing(void);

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
    char* CD_comstr[kCommandNameSlots];
    char* CD_intstr[kInterruptNameSlots];
}

// NOLINTEND(readability-identifier-naming)

namespace
{
struct CdDrive
{
    bof3::DiscSource* source = nullptr;
    std::array<std::uint8_t, bof3::kRawSectorSize> raw{};
    std::array<std::uint8_t, kResultBytes> last_result{};
    std::size_t last_result_size = 0;
    int last_interrupt = kComplete;
    std::uint32_t lba = 0;
    unsigned getsector_calls = 0;
    std::uint8_t filter_file = 0;
    std::uint8_t filter_channel = 0;
    std::uint64_t budget_num = 0;
    bool reading = false;
    bool valid = false;
    bool has_header = false;
    bool consumed = false;
    bool fast_cd_load = false;

    void CacheResult(const std::uint8_t* result, std::size_t size, int interrupt)
    {
        last_result.fill(0);
        size = std::min(size, last_result.size());
        std::memcpy(last_result.data(), result, size);
        last_result_size = size;
        last_interrupt = interrupt;
    }

    void CopyLastResult(std::uint8_t* result, std::size_t size) const
    {
        if (result != nullptr)
        {
            std::memcpy(result, last_result.data(), size);
        }
    }

    void StatusResult(std::uint8_t* result, int interrupt)
    {
        std::array<std::uint8_t, kResultBytes> status{};
        status[0] = static_cast<std::uint8_t>(CD_status);
        CacheResult(status.data(), kStatusResultBytes, interrupt);
        if (result != nullptr)
        {
            std::memcpy(result, status.data(), kStatusResultBytes);
        }
    }

    [[nodiscard]] bool IsAdpcm() const
    {
        const std::uint8_t submode = raw[kSubmodeOffset];
        return (CD_mode & kModeRt) != 0 && (submode & kSubmodeAudio) != 0 &&
               (submode & kSubmodeRealtime) != 0;
    }

    [[nodiscard]] bool PassesFilter() const
    {
        return (CD_mode & kModeFilter) == 0 ||
               (raw[kFileOffset] == filter_file && raw[kChannelOffset] == filter_channel);
    }

    static void FlushAudioBuffers()
    {
        bof3::XaReset();
        Psyz_SpuFlushCdRing();
    }

    void StartReading()
    {
        lba = static_cast<std::uint32_t>(CdPosToInt(&CD_pos));
        valid = false;
        consumed = false;
        getsector_calls = 0;
        reading = true;
        CD_status |= kStatRead;
        if ((CD_mode & kModeRt) != 0)
        {
            FlushAudioBuffers();
        }
    }

    void StopReading()
    {
        reading = false;
        valid = false;
        consumed = false;
        budget_num = 0;
        CD_status &= ~kStatRead;
        FlushAudioBuffers();
    }

    void SeekToPosition()
    {
        reading = false;
        valid = false;
        consumed = false;
        getsector_calls = 0;
        budget_num = 0;
        CD_status &= ~kStatRead;
        lba = static_cast<std::uint32_t>(CdPosToInt(&CD_pos));
        has_header = source != nullptr && source->ReadSector(lba, raw.data());
    }

    void GetLocLResult(std::uint8_t* result)
    {
        std::array<std::uint8_t, kResultBytes> loc{};
        if (has_header)
        {
            std::memcpy(loc.data(), raw.data() + kAddressOffset, kResultBytes);
        }
        else
        {
            const std::uint32_t frames = lba + kLeadInFrames;
            loc[0] = ToBcd(frames / (kSecondsPerMinute * kFramesPerSecond));
            loc[1] = ToBcd((frames / kFramesPerSecond) % kSecondsPerMinute);
            loc[2] = ToBcd(frames % kFramesPerSecond);
            loc[kLocModeOffset] = kMode2Form;
            loc[kLocSubFileOffset] = filter_file;
            loc[kLocSubChannelOffset] = filter_channel;
        }
        CacheResult(loc.data(), kResultBytes, kComplete);
        if (result != nullptr)
        {
            std::memcpy(result, loc.data(), kResultBytes);
        }
    }

    bool LoadSector()
    {
        if (source == nullptr || !source->ReadSector(lba, raw.data()))
        {
            return false;
        }
        valid = true;
        has_header = true;
        consumed = false;
        getsector_calls = 0;
        return true;
    }

    bool StepSector()
    {
        if (!valid && !LoadSector())
        {
            CD_status |= kStatError;
            budget_num = 0;
            return false;
        }
        budget_num -= kVSyncRateNum;
        if (IsAdpcm())
        {
            if (PassesFilter())
            {
                bof3::XaPlay(raw.data());
            }
            valid = false;
            ++lba;
            return true;
        }
        if (CD_cbready == nullptr)
        {
            budget_num = 0;
            return false;
        }
        std::array<std::uint8_t, kResultBytes> result{};
        result[0] = static_cast<std::uint8_t>(CD_status);
        CD_cbready(static_cast<unsigned char>(kDataReady), result.data());
        if (!consumed)
        {
            return false;
        }
        valid = false;
        ++lba;
        return true;
    }
};

CdDrive s_drive;

int ApplyParamCommand(CdCommand command, const std::uint8_t* param, std::uint8_t* result)
{
    if (param == nullptr)
    {
        return kParamMissingError;
    }
    if (command == CdCommand::SetLoc)
    {
        std::memcpy(&CD_pos, param, sizeof(CD_pos));
    }
    else if (command == CdCommand::SetFilter)
    {
        s_drive.filter_file = param[0];
        s_drive.filter_channel = param[1];
    }
    else if (command == CdCommand::SetMode)
    {
        CD_mode = *param;
    }
    s_drive.StatusResult(result, kComplete);
    return 0;
}

int ExecuteCommand(std::uint8_t raw_command, const std::uint8_t* param, std::uint8_t* result)
{
    CD_com = raw_command;
    const auto command = static_cast<CdCommand>(raw_command);
    switch (command)
    {
    case CdCommand::SetLoc:
    case CdCommand::SetFilter:
    case CdCommand::SetMode:
        return ApplyParamCommand(command, param, result);
    case CdCommand::ReadN:
    case CdCommand::ReadS:
        s_drive.StartReading();
        s_drive.StatusResult(result, kComplete);
        return 0;
    case CdCommand::Stop:
    case CdCommand::Pause:
    case CdCommand::Reset:
        s_drive.StopReading();
        s_drive.StatusResult(result, kComplete);
        return 0;
    case CdCommand::Mute:
    case CdCommand::Demute:
        bof3::XaSetMute(command == CdCommand::Mute);
        s_drive.StatusResult(result, kComplete);
        return 0;
    case CdCommand::GetLocL:
        s_drive.GetLocLResult(result);
        return 0;
    case CdCommand::SeekL:
    case CdCommand::SeekP:
        s_drive.SeekToPosition();
        s_drive.StatusResult(result, kComplete);
        return 0;
    case CdCommand::Nop:
    case CdCommand::Standby:
        s_drive.StatusResult(result, kComplete);
        return 0;
    }
    std::fprintf(stderr, "bof3: CD command 0x%02X is not served\n", raw_command);
    s_drive.StatusResult(result, kComplete);
    return 0;
}

void DeliverFastSectors()
{
    for (std::size_t i = 0; i < kFastLoadSectorsPerVBlank && s_drive.reading; ++i)
    {
        s_drive.budget_num = kVSyncRateNum;
        if (!s_drive.StepSector())
        {
            return;
        }
    }
    s_drive.budget_num = 0;
}

}

namespace bof3
{
void AttachDiscDrive(DiscSource& source)
{
    s_drive.source = &source;
    s_drive.has_header = false;
    s_drive.valid = false;
    s_drive.reading = false;
}

void SetFastCdLoad(bool enabled)
{
    s_drive.fast_cd_load = enabled;
}

bool FastCdLoadEnabled()
{
    return s_drive.fast_cd_load;
}

void DeliverCdSectors()
{
    if (s_drive.fast_cd_load && s_drive.reading && (CD_mode & kModeRt) == 0U)
    {
        DeliverFastSectors();
        return;
    }
    const std::uint64_t rate =
        (CD_mode & kModeSpeed) != 0 ? kDoubleSpeedSectors : kSingleSpeedSectors;
    s_drive.budget_num = std::min(s_drive.budget_num + (rate * kVSyncRateDen), kMaxBudgetNum);
    while (s_drive.budget_num >= kVSyncRateNum && s_drive.reading)
    {
        if (!s_drive.StepSector())
        {
            return;
        }
    }
    if (!s_drive.reading)
    {
        s_drive.budget_num = 0;
    }
}

}

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    int CD_sync(int mode, std::uint8_t* result)
    {
        (void)mode;
        s_drive.CopyLastResult(result, s_drive.last_result_size);
        return s_drive.last_interrupt;
    }

    int CD_ready(int mode, std::uint8_t* result)
    {
        (void)mode;
        if (!s_drive.reading || !s_drive.valid)
        {
            return kNoIntr;
        }
        if (result != nullptr)
        {
            result[0] = static_cast<std::uint8_t>(CD_status);
        }
        return kDataReady;
    }

    int CD_cw(std::uint8_t command, std::uint8_t* param, std::uint8_t* result, std::int32_t timeout)
    {
        (void)timeout;
        const int status = ExecuteCommand(command, param, result);
        if (status == 0 && CD_cbsync != nullptr)
        {
            CD_cbsync(static_cast<unsigned char>(s_drive.last_interrupt),
                      s_drive.last_result.data());
        }
        Psyz_KernelRaise(kHwCdRom, kEvSpTrap);
        return status;
    }

    int CD_getsector(void* destination, int words)
    {
        const std::size_t bytes = static_cast<std::size_t>(words) * kWordBytes;
        if (!s_drive.valid || destination == nullptr)
        {
            return -1;
        }
        const std::size_t offset = s_drive.getsector_calls == 0 ? kHeaderGetSize : kUserOffset;
        if (offset + bytes > s_drive.raw.size())
        {
            return -1;
        }
        std::memcpy(destination, s_drive.raw.data() + offset, bytes);
        ++s_drive.getsector_calls;
        if (offset == kUserOffset)
        {
            s_drive.consumed = true;
            s_drive.getsector_calls = 0;
        }
        return 0;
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
        CD_cbready = nullptr;
        CD_cbsync = nullptr;
        CD_status1 = 0;
        CD_status = 0;
    }

    int CD_vol(CdlATV* volume)
    {
        bof3::XaSetVolume({.left_to_left = volume->val0,
                           .left_to_right = volume->val1,
                           .right_to_right = volume->val2,
                           .right_to_left = volume->val3});
        return 0;
    }

    int CD_initvol(void)
    {
        CdlATV volume = {kDefaultAtvVolume, 0, kDefaultAtvVolume, 0};
        if (Psyz_SpuRead(kSpuMainVolumeCurrentLeft) == 0 &&
            Psyz_SpuRead(kSpuMainVolumeCurrentRight) == 0)
        {
            Psyz_SpuWrite(kSpuMainVolumeLeft, kSpuUnityVolume);
            Psyz_SpuWrite(kSpuMainVolumeRight, kSpuUnityVolume);
        }
        Psyz_SpuWrite(kSpuCdVolumeLeft, kSpuUnityVolume);
        Psyz_SpuWrite(kSpuCdVolumeRight, kSpuUnityVolume);
        Psyz_SpuWrite(kSpuControl, kSpuControlOn);
        return CD_vol(&volume);
    }

    int CD_init(void)
    {
        CD_com = 0;
        CD_mode = 0;
        CD_initintr();
        ResetCallback();
        CD_cw(static_cast<std::uint8_t>(CdCommand::Nop), nullptr, nullptr, 0);
        if (CD_cw(static_cast<std::uint8_t>(CdCommand::Reset), nullptr, nullptr, 0) != 0 ||
            CD_cw(static_cast<std::uint8_t>(CdCommand::Demute), nullptr, nullptr, 0) != 0)
        {
            return -1;
        }
        return CD_sync(0, nullptr) == kComplete ? 0 : -1;
    }

    int CdInit(void)
    {
        return CD_init() == 0 && CD_initvol() == 0 ? 1 : 0;
    }

    int CdReading(void)
    {
        return s_drive.reading ? 1 : 0;
    }

    void ExecCd(void) {}

    int CdRead(int sectors, std::uint32_t* buffer, int mode)
    {
        if (sectors <= 0 || s_drive.source == nullptr)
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
        const auto lba = static_cast<std::uint32_t>(CdPosToInt(&CD_pos));
        auto* out = reinterpret_cast<std::uint8_t*>(buffer);
        std::array<std::uint8_t, bof3::kRawSectorSize> raw{};
        for (int i = 0; i < sectors; ++i)
        {
            if (!s_drive.source->ReadSector(lba + static_cast<std::uint32_t>(i), raw.data()))
            {
                break;
            }
            std::memcpy(out + (static_cast<std::size_t>(i) * size), raw.data() + offset, size);
        }
        return 1;
    }

    int CdReadSync(int mode, std::uint8_t* result)
    {
        (void)mode;
        s_drive.CopyLastResult(result, s_drive.last_result.size());
        return 0;
    }
}

// NOLINTEND(readability-identifier-naming)

namespace bof3
{
namespace
{
constexpr std::size_t kCdSnapPadBytes = 3U;

struct CdSnapshotPod
{
    std::array<std::uint8_t, kRawSectorSize> raw{};
    std::array<std::uint8_t, kResultBytes> last_result{};
    std::uint32_t last_result_size = 0;
    std::int32_t last_interrupt = kComplete;
    std::uint32_t lba = 0;
    std::uint32_t getsector_calls = 0;
    std::uint64_t budget_num = 0;
    std::int32_t cd_status = 0;
    std::int32_t cd_status1 = 0;
    std::int32_t cd_cbread = 0;
    CdlLOC cd_pos{};
    std::uint8_t cd_mode = 0;
    std::uint8_t cd_com = 0;
    std::uint8_t filter_file = 0;
    std::uint8_t filter_channel = 0;
    std::uint8_t flags = 0;
    std::array<std::uint8_t, kCdSnapPadBytes> pad{};
};

constexpr std::uint8_t kCdFlagReading = 0x01U;
constexpr std::uint8_t kCdFlagValid = 0x02U;
constexpr std::uint8_t kCdFlagHasHeader = 0x04U;
constexpr std::uint8_t kCdFlagConsumed = 0x08U;
}

std::vector<std::uint8_t> CaptureCdSnapshot()
{
    CdSnapshotPod pod{};
    pod.raw = s_drive.raw;
    pod.last_result = s_drive.last_result;
    pod.last_result_size = static_cast<std::uint32_t>(s_drive.last_result_size);
    pod.last_interrupt = static_cast<std::int32_t>(s_drive.last_interrupt);
    pod.lba = s_drive.lba;
    pod.getsector_calls = s_drive.getsector_calls;
    pod.budget_num = s_drive.budget_num;
    pod.cd_status = static_cast<std::int32_t>(CD_status);
    pod.cd_status1 = static_cast<std::int32_t>(CD_status1);
    pod.cd_cbread = static_cast<std::int32_t>(CD_cbread);
    pod.cd_pos = CD_pos;
    pod.cd_mode = CD_mode;
    pod.cd_com = CD_com;
    pod.filter_file = s_drive.filter_file;
    pod.filter_channel = s_drive.filter_channel;
    pod.flags = static_cast<std::uint8_t>(
        (s_drive.reading ? kCdFlagReading : 0U) | (s_drive.valid ? kCdFlagValid : 0U) |
        (s_drive.has_header ? kCdFlagHasHeader : 0U) | (s_drive.consumed ? kCdFlagConsumed : 0U));
    std::vector<std::uint8_t> out(sizeof(pod));
    std::memcpy(out.data(), &pod, sizeof(pod));
    return out;
}

bool RestoreCdSnapshot(std::span<const std::uint8_t> data)
{
    if (data.size() != sizeof(CdSnapshotPod))
    {
        return false;
    }
    CdSnapshotPod pod{};
    std::memcpy(&pod, data.data(), sizeof(pod));
    s_drive.raw = pod.raw;
    s_drive.last_result = pod.last_result;
    s_drive.last_result_size = std::min<std::size_t>(pod.last_result_size, kResultBytes);
    s_drive.last_interrupt = static_cast<int>(pod.last_interrupt);
    s_drive.lba = pod.lba;
    s_drive.getsector_calls = pod.getsector_calls;
    s_drive.budget_num = pod.budget_num;
    CD_status = static_cast<int>(pod.cd_status);
    CD_status1 = static_cast<int>(pod.cd_status1);
    CD_cbread = static_cast<int>(pod.cd_cbread);
    CD_pos = pod.cd_pos;
    CD_mode = pod.cd_mode;
    CD_com = pod.cd_com;
    s_drive.filter_file = pod.filter_file;
    s_drive.filter_channel = pod.filter_channel;
    s_drive.reading = (pod.flags & kCdFlagReading) != 0U;
    s_drive.valid = (pod.flags & kCdFlagValid) != 0U;
    s_drive.has_header = (pod.flags & kCdFlagHasHeader) != 0U;
    s_drive.consumed = (pod.flags & kCdFlagConsumed) != 0U;
    XaReset();
    Psyz_SpuFlushCdRing();
    return true;
}

}
