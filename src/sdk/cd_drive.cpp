#include "cd_drive.h"

#include "disc/disc_source.h"
#include "sdk/cd.h"

#include "cd_xa.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

extern "C" {
struct CdlLOC {
    std::uint8_t minute, second, sector, track;
};

struct CdlATV {
    std::uint8_t val0, val1, val2, val3;
};

using CdlCB = void (*)(unsigned char, unsigned char*);

int CdPosToInt(CdlLOC* pos);
void ResetCallback(void);
void Psyz_KernelRaise(unsigned int desc, unsigned int spec);
void Psyz_SpuWrite(unsigned int reg_offset, unsigned short value);
unsigned short Psyz_SpuRead(unsigned int reg_offset);
}

extern "C" {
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
char* CD_comstr[32];
char* CD_intstr[8];
}

namespace {
constexpr unsigned kHwCdRom = 0xF0000003U;
constexpr unsigned kEvSpTrap = 0x1000U;
constexpr unsigned kSpuMainVolumeLeft = 0x180U;
constexpr unsigned kSpuMainVolumeRight = 0x182U;
constexpr unsigned kSpuMainVolumeCurrentLeft = 0x184U;
constexpr unsigned kSpuMainVolumeCurrentRight = 0x186U;
constexpr unsigned kSpuControl = 0x1AAU;
constexpr unsigned kSpuCdVolumeLeft = 0x1B0U;
constexpr unsigned kSpuCdVolumeRight = 0x1B2U;
constexpr std::uint16_t kSpuUnityVolume = 0x3FFFU;
constexpr std::uint16_t kSpuControlOn = 0xC001U;
constexpr int kNoIntr = 0;
constexpr int kDataReady = 1;
constexpr int kComplete = 2;
constexpr int kStatRead = 0x20;
constexpr int kStatError = 0x01;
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
constexpr std::uint64_t kVSyncRateNum = 60000;
constexpr std::uint64_t kVSyncRateDen = 1001;
constexpr std::uint64_t kSingleSpeedSectors = 75;
constexpr std::uint64_t kDoubleSpeedSectors = 150;
constexpr std::uint64_t kMaxBudgetNum = 16 * kVSyncRateNum;
constexpr std::size_t kSectorUserSize = 2048;
constexpr std::size_t kResultBytes = 8;

enum Command : std::uint8_t {
    kNop = 0x01,
    kSetloc = 0x02,
    kReadN = 0x06,
    kStandby = 0x07,
    kStop = 0x08,
    kPause = 0x09,
    kReset = 0x0A,
    kMute = 0x0B,
    kDemute = 0x0C,
    kSetfilter = 0x0D,
    kSetmode = 0x0E,
    kGetlocL = 0x10,
    kSeekL = 0x15,
    kSeekP = 0x16,
    kReadS = 0x1B,
};

struct Drive {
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
    bool consumed = false;
};

Drive g_drive;

void CacheResult(const std::uint8_t* result, std::size_t size, int interrupt) {
    g_drive.last_result.fill(0);
    size = std::min(size, g_drive.last_result.size());
    std::memcpy(g_drive.last_result.data(), result, size);
    g_drive.last_result_size = size;
    g_drive.last_interrupt = interrupt;
}

void StatusResult(std::uint8_t* result, int interrupt) {
    if (result) {
        result[0] = static_cast<std::uint8_t>(CD_status);
        result[1] = 0;
        result[2] = 0;
        result[3] = 0;
        CacheResult(result, 4, interrupt);
    }
}

bool IsAdpcm(const std::uint8_t* raw) {
    const std::uint8_t submode = raw[kSubmodeOffset];
    return (CD_mode & kModeRt) != 0 && (submode & kSubmodeAudio) != 0 &&
           (submode & kSubmodeRealtime) != 0;
}

bool PassesFilter(const std::uint8_t* raw) {
    return (CD_mode & kModeFilter) == 0 || (raw[kFileOffset] == g_drive.filter_file &&
                                            raw[kChannelOffset] == g_drive.filter_channel);
}

void StartReading() {
    g_drive.lba = static_cast<std::uint32_t>(CdPosToInt(&CD_pos));
    g_drive.valid = false;
    g_drive.getsector_calls = 0;
    g_drive.reading = true;
    CD_status |= kStatRead;
    if ((CD_mode & kModeRt) != 0) {
        bof3::cd::XaReset();
    }
}

void StopReading() {
    g_drive.reading = false;
    g_drive.valid = false;
    CD_status &= ~kStatRead;
}

void GetLocLResult(std::uint8_t* result) {
    if (!result) {
        return;
    }
    std::memcpy(result, g_drive.raw.data() + kAddressOffset, 4);
    result[4] = g_drive.filter_file;
    result[5] = g_drive.filter_channel;
    result[6] = 0;
    result[7] = 0;
    CacheResult(result, kResultBytes, kComplete);
}

int ParamCommand(std::uint8_t command, const std::uint8_t* param) {
    if (!param) {
        return -2;
    }
    if (command == kSetloc) {
        std::memcpy(&CD_pos, param, sizeof(CD_pos));
    } else if (command == kSetfilter) {
        g_drive.filter_file = param[0];
        g_drive.filter_channel = param[1];
    } else if (command == kSetmode) {
        CD_mode = *param;
    }
    return 0;
}

int Command(std::uint8_t command, const std::uint8_t* param, std::uint8_t* result) {
    CD_com = command;
    switch (command) {
        case kSetloc:
        case kSetfilter:
        case kSetmode:
            return ParamCommand(command, param);
        case kReadN:
        case kReadS:
            StartReading();
            return 0;
        case kStop:
        case kPause:
            StopReading();
            return 0;
        case kMute:
        case kDemute:
            bof3::cd::XaSetMute(command == kMute);
            return 0;
        case kGetlocL:
            GetLocLResult(result);
            return 0;
        case kNop:
            StatusResult(result, kComplete);
            return 0;
        case kStandby:
        case kReset:
        case kSeekL:
        case kSeekP:
            return 0;
        default:
            std::fprintf(stderr, "bof3: CD command 0x%02X is not served\n", command);
            return 0;
    }
}

bool LoadSector() {
    if (!g_drive.source || !g_drive.source->ReadSector(g_drive.lba, g_drive.raw.data())) {
        return false;
    }
    g_drive.valid = true;
    g_drive.consumed = false;
    g_drive.getsector_calls = 0;
    return true;
}

void FinishSector() {
    if (g_drive.consumed) {
        g_drive.valid = false;
        ++g_drive.lba;
    }
}

}

namespace bof3 {
void AttachDiscDrive(DiscSource& source) {
    g_drive.source = &source;
}

void DeliverCdSectors() {
    const std::uint64_t rate =
        (CD_mode & kModeSpeed) != 0 ? kDoubleSpeedSectors : kSingleSpeedSectors;
    g_drive.budget_num = std::min(g_drive.budget_num + (rate * kVSyncRateDen), kMaxBudgetNum);
    while (g_drive.budget_num >= kVSyncRateNum && g_drive.reading) {
        if (!g_drive.valid && !LoadSector()) {
            CD_status |= kStatError;
            g_drive.budget_num = 0;
            return;
        }
        g_drive.budget_num -= kVSyncRateNum;
        if (IsAdpcm(g_drive.raw.data())) {
            if (PassesFilter(g_drive.raw.data())) {
                cd::XaPlay(g_drive.raw.data());
            }
            g_drive.valid = false;
            ++g_drive.lba;
            continue;
        }
        if (!CD_cbready) {
            g_drive.budget_num = 0;
            return;
        }
        std::array<std::uint8_t, kResultBytes> result{};
        result[0] = static_cast<std::uint8_t>(CD_status);
        CD_cbready(static_cast<unsigned char>(kDataReady), result.data());
        FinishSector();
    }
    if (!g_drive.reading) {
        g_drive.budget_num = 0;
    }
}

}

extern "C" {
int CD_sync(int mode, std::uint8_t* result) {
    (void)mode;
    if (result) {
        std::memcpy(result, g_drive.last_result.data(), g_drive.last_result_size);
    }
    return g_drive.last_interrupt;
}

int CD_ready(int mode, std::uint8_t* result) {
    (void)mode;
    if (!g_drive.reading || !g_drive.valid) {
        return kNoIntr;
    }
    if (result) {
        result[0] = static_cast<std::uint8_t>(CD_status);
    }
    return kDataReady;
}

int CD_cw(std::uint8_t command, std::uint8_t* param, std::uint8_t* result, std::int32_t timeout) {
    (void)timeout;
    const int status = Command(command, param, result);
    Psyz_KernelRaise(kHwCdRom, kEvSpTrap);
    return status;
}

int CD_getsector(void* destination, int words) {
    const std::size_t bytes = static_cast<std::size_t>(words) * 4U;
    if (!g_drive.valid || !destination) {
        return -1;
    }
    const std::size_t offset = g_drive.getsector_calls == 0 ? kHeaderGetSize : kUserOffset;
    if (offset + bytes > g_drive.raw.size()) {
        return -1;
    }
    std::memcpy(destination, g_drive.raw.data() + offset, bytes);
    ++g_drive.getsector_calls;
    if (offset == kUserOffset) {
        g_drive.consumed = true;
        g_drive.getsector_calls = 0;
    }
    return 0;
}

int CD_getsector2(void* destination, int words) {
    (void)destination;
    (void)words;
    return 0;
}

int CD_datasync(int mode) {
    (void)mode;
    return 0;
}

void CD_flush(void) {}

void CD_initintr(void) {
    CD_cbready = nullptr;
    CD_cbsync = nullptr;
    CD_status1 = 0;
    CD_status = 0;
}

int CD_vol(CdlATV* volume) {
    bof3::cd::XaSetVolume({.left_to_left = volume->val0,
                           .left_to_right = volume->val1,
                           .right_to_right = volume->val2,
                           .right_to_left = volume->val3});
    return 0;
}

int CD_initvol(void) {
    CdlATV volume = {128, 0, 128, 0};
    if (Psyz_SpuRead(kSpuMainVolumeCurrentLeft) == 0 &&
        Psyz_SpuRead(kSpuMainVolumeCurrentRight) == 0) {
        Psyz_SpuWrite(kSpuMainVolumeLeft, kSpuUnityVolume);
        Psyz_SpuWrite(kSpuMainVolumeRight, kSpuUnityVolume);
    }
    Psyz_SpuWrite(kSpuCdVolumeLeft, kSpuUnityVolume);
    Psyz_SpuWrite(kSpuCdVolumeRight, kSpuUnityVolume);
    Psyz_SpuWrite(kSpuControl, kSpuControlOn);
    return CD_vol(&volume);
}

int CD_init(void) {
    CD_com = 0;
    CD_mode = 0;
    CD_initintr();
    ResetCallback();
    CD_cw(kNop, nullptr, nullptr, 0);
    if (CD_cw(kReset, nullptr, nullptr, 0) != 0 || CD_cw(kDemute, nullptr, nullptr, 0) != 0) {
        return -1;
    }
    return CD_sync(0, nullptr) == kComplete ? 0 : -1;
}

int CdInit(void) {
    return CD_init() == 0 && CD_initvol() == 0 ? 1 : 0;
}

int CdReading(void) {
    return g_drive.reading ? 1 : 0;
}

void ExecCd(void) {}

int CdRead(int sectors, std::uint32_t* buffer, int mode) {
    if (sectors <= 0 || !g_drive.source) {
        return 0;
    }
    std::size_t size = kSectorUserSize;
    std::size_t offset = kUserOffset;
    const auto bits = static_cast<std::uint8_t>(mode & (kModeSize0 | kModeSize1));
    if (bits == kModeSize1) {
        size = 2340;
        offset = kAddressOffset;
    } else if (bits != 0) {
        size = 2328;
    }
    auto lba = static_cast<std::uint32_t>(CdPosToInt(&CD_pos));
    auto* out = reinterpret_cast<std::uint8_t*>(buffer);
    std::array<std::uint8_t, bof3::kRawSectorSize> raw{};
    for (int i = 0; i < sectors; ++i) {
        if (!g_drive.source->ReadSector(lba + static_cast<std::uint32_t>(i), raw.data())) {
            break;
        }
        std::memcpy(out + (static_cast<std::size_t>(i) * size), raw.data() + offset, size);
    }
    return 1;
}

int CdReadSync(int mode, std::uint8_t* result) {
    (void)mode;
    if (result) {
        std::memcpy(result, g_drive.last_result.data(), g_drive.last_result.size());
    }
    return 0;
}
}
