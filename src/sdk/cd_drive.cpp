#include "cd_drive.h"
#include "cd_xa.h"
#include "disc/disc_source.h"
#include "sdk/cd.h"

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

struct StHEADER {
    std::uint16_t id, type, secCount, nSectors;
    std::uint32_t frameCount, frameSize;
    std::uint16_t width, height;
    std::uint32_t dummy1, dummy2;
    CdlLOC loc;
};

using CdlCB = void (*)(unsigned char, unsigned char*);

int CdPosToInt(CdlLOC* pos);
int VSync(int mode);
std::uint32_t psyz_StGetNext(std::uint32_t** addr, std::uint32_t** header);
void ResetCallback(void);
void Psyz_KernelRaise(unsigned int desc, unsigned int spec);
void data_ready_callback(void);
int init_ring_status(std::int32_t start, std::uint32_t count);

extern StHEADER* StRingAddr;
extern volatile std::int32_t StRingSize;
extern std::int32_t StRingIdx1, StRingIdx2, StFinalSector;
extern std::int32_t Stframe_no, StEndFrame, StStartFrame, StSTART_FLAG;
extern std::int32_t StCHANNEL, CChannel;
extern std::int16_t Stsector_offset;
extern void (*StFunc2)(void);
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
constexpr int kNoIntr = 0;
constexpr int kDataReady = 1;
constexpr int kComplete = 2;
constexpr int kDiskError = 5;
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
constexpr double kVSyncRate = 60000.0 / 1001.0;
constexpr double kSingleSpeedSectors = 75.0;
constexpr double kDoubleSpeedSectors = 150.0;
constexpr double kMaxBudget = 16.0;
constexpr std::size_t kSectorUserSize = 2048;
constexpr std::size_t kStreamHeaderBytes = 32;
constexpr std::size_t kStreamPayloadBytes = kSectorUserSize - kStreamHeaderBytes;
constexpr std::size_t kStreamSectorWords = 0x3F;
constexpr std::uint16_t kStreamMagic = 0x160;
constexpr unsigned kStreamChannelShift = 10;
constexpr unsigned kStreamChannelMask = 0x1F;
constexpr std::uint16_t kSlotFilled = 3;
constexpr std::uint16_t kSlotOverflow = 1;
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
    double budget = 0.0;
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
    return (CD_mode & kModeFilter) == 0 ||
           (raw[kFileOffset] == g_drive.filter_file && raw[kChannelOffset] == g_drive.filter_channel);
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

int Command(std::uint8_t command, const std::uint8_t* param, std::uint8_t* result) {
    CD_com = command;
    switch (command) {
    case kSetloc:
        if (!param) {
            return -2;
        }
        std::memcpy(&CD_pos, param, sizeof(CD_pos));
        return 0;
    case kReadN:
    case kReadS:
        StartReading();
        return 0;
    case kSetfilter:
        if (!param) {
            return -2;
        }
        g_drive.filter_file = param[0];
        g_drive.filter_channel = param[1];
        return 0;
    case kSetmode:
        if (!param) {
            return -2;
        }
        CD_mode = *param;
        return 0;
    case kStop:
    case kPause:
        StopReading();
        return 0;
    case kMute:
        bof3::cd::XaSetMute(true);
        return 0;
    case kDemute:
        bof3::cd::XaSetMute(false);
        return 0;
    case kGetlocL:
        if (result) {
            std::memcpy(result, g_drive.raw.data() + kAddressOffset, 4);
            result[4] = g_drive.filter_file;
            result[5] = g_drive.filter_channel;
            result[6] = 0;
            result[7] = 0;
            CacheResult(result, kResultBytes, kComplete);
        }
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

void FinishSector(bool stream) {
    if (stream || g_drive.consumed) {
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
    g_drive.budget =
        std::min(g_drive.budget + (((CD_mode & kModeSpeed) != 0 ? kDoubleSpeedSectors
                                                                : kSingleSpeedSectors) /
                                   kVSyncRate),
                 kMaxBudget);
    while (g_drive.budget >= 1.0 && g_drive.reading) {
        if (!g_drive.valid && !LoadSector()) {
            CD_status |= kStatError;
            g_drive.budget = 0.0;
            return;
        }
        g_drive.budget -= 1.0;
        const bool stream = (CD_mode & kModeRt) != 0;
        if (IsAdpcm(g_drive.raw.data())) {
            if (PassesFilter(g_drive.raw.data())) {
                cd::XaPlay(g_drive.raw.data());
            }
            g_drive.valid = false;
            ++g_drive.lba;
            continue;
        }
        if (!CD_cbready) {
            g_drive.budget = 0.0;
            return;
        }
        std::array<std::uint8_t, kResultBytes> result{};
        result[0] = static_cast<std::uint8_t>(CD_status);
        CD_cbready(static_cast<unsigned char>(kDataReady), result.data());
        FinishSector(stream);
    }
    if (!g_drive.reading) {
        g_drive.budget = 0.0;
    }
}

}

extern "C" {
void StCdInterrupt(void) {
    if (StFinalSector == 1 || !g_drive.valid || g_drive.consumed) {
        return;
    }
    g_drive.consumed = true;
    const std::uint8_t* user = g_drive.raw.data() + kUserOffset;
    auto* header = reinterpret_cast<StHEADER*>(&StRingAddr[StRingIdx1]);
    auto* words = reinterpret_cast<std::uint16_t*>(header);
    if (words[0] != 0) {
        return;
    }
    std::memcpy(header, user, kStreamHeaderBytes);
    std::memcpy(&header->loc, g_drive.raw.data() + kAddressOffset, sizeof(CdlLOC));
    if (StSTART_FLAG == 1 && StStartFrame != 0) {
        if (StStartFrame != words[4]) {
            words[0] = 0;
            return;
        }
        StSTART_FLAG = 0;
    }
    if (words[0] != kStreamMagic ||
        ((words[1] >> kStreamChannelShift) & kStreamChannelMask) !=
            static_cast<unsigned>(CChannel)) {
        words[0] = 0;
        return;
    }
    if (Stsector_offset != static_cast<std::int16_t>(words[2]) ||
        (Stframe_no != 0 && Stframe_no != words[4])) {
        Stframe_no = 0;
        Stsector_offset = 0;
        init_ring_status(StRingIdx2, static_cast<std::uint32_t>(StRingIdx1 - StRingIdx2));
        StRingIdx1 = StRingIdx2;
        words[0] = 0;
        return;
    }
    if (words[2] == 0) {
        Stsector_offset = 0;
        Stframe_no = words[4];
        if (StEndFrame != 0 && static_cast<std::uint32_t>(Stframe_no) >=
                                   static_cast<std::uint32_t>(StEndFrame)) {
            Stframe_no = 0;
            Stsector_offset = 0;
            init_ring_status(StRingIdx2, static_cast<std::uint32_t>(StRingIdx1 - StRingIdx2));
            StRingIdx1 = StRingIdx2;
            words[0] = 0;
            StSTART_FLAG = 1;
            if (StFunc2) {
                StFunc2();
            }
            return;
        }
        if (static_cast<std::uint32_t>(StRingSize - StRingIdx1 - 1) < words[3]) {
            if (StEndFrame == 0) {
                words[0] = kSlotOverflow;
                StSTART_FLAG = 1;
                if (StFunc2) {
                    StFunc2();
                }
                return;
            }
            if (static_cast<std::int16_t>(StRingAddr->id) != 0) {
                words[0] = 0;
                return;
            }
            words[0] = kSlotOverflow;
            StRingIdx1 = 0;
            std::memcpy(StRingAddr, header, kStreamHeaderBytes);
            header = StRingAddr;
            words = reinterpret_cast<std::uint16_t*>(header);
        }
        StRingIdx2 = StRingIdx1;
    }
    ++Stsector_offset;
    auto* payload = reinterpret_cast<std::uint8_t*>(&StRingAddr[StRingSize]) +
                    (static_cast<std::size_t>(StRingIdx1) * kStreamSectorWords * sizeof(StHEADER));
    std::memcpy(payload, user + kStreamHeaderBytes, kStreamPayloadBytes);
    const bool final_sector = static_cast<std::uint16_t>(words[3] - 1) == words[2];
    if (final_sector) {
        StFinalSector = 1;
        Stsector_offset = 0;
        Stframe_no = 0;
        CChannel = StCHANNEL;
    }
    words[0] = kSlotFilled;
    ++StRingIdx1;
    if (final_sector) {
        data_ready_callback();
    }
}

int CD_sync(int, std::uint8_t* result) {
    if (result) {
        std::memcpy(result, g_drive.last_result.data(), g_drive.last_result_size);
    }
    return g_drive.last_interrupt;
}

int CD_ready(int, std::uint8_t* result) {
    if (!g_drive.reading || !g_drive.valid) {
        return kNoIntr;
    }
    if (result) {
        result[0] = static_cast<std::uint8_t>(CD_status);
    }
    return kDataReady;
}

int CD_cw(std::uint8_t command, std::uint8_t* param, std::uint8_t* result, std::int32_t) {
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

int CD_getsector2(void*, int) {
    return 0;
}

int CD_datasync(int) {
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
    return CD_init() == 0 ? 1 : 0;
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

int CdReadSync(int, std::uint8_t* result) {
    if (result) {
        std::memcpy(result, g_drive.last_result.data(), g_drive.last_result.size());
    }
    return 0;
}
}

extern "C" std::uint32_t StGetNext(std::uint32_t** addr, std::uint32_t** header) {
    const std::uint32_t ready = psyz_StGetNext(addr, header);
    if (ready != 0 && g_drive.reading) {
        VSync(0);
    }
    return ready;
}
