#include "sdk/cd.h"

#include "core/call_hooks.h"
#include "core/log.h"
#include "disc/disc_source.h"

#include <psyz/cd.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string>
#include <utility>

extern "C" {
using CdlCB = void (*)(unsigned char, unsigned char*);
CdlCB CdReadyCallback(CdlCB func);
int CdReady(int mode, unsigned char* result);
int psyz_CdGetSector(void* madr, int size);
}

namespace {
constexpr int kCdlDataReady = 1;
constexpr double kSectorsPerSecond = 150.0;
constexpr int kMaxSectorsPerCall = 16;
constexpr std::uint32_t kSectorWords = 0x200U;

bof3::DiscSource* g_source;

std::uint32_t g_code_begin;
std::uint32_t g_code_end;

int ReadSector(PsyzCdRead* read) {
    if (!g_source || read->size > bof3::kRawSectorSize) {
        return -1;
    }
    std::uint8_t raw[bof3::kRawSectorSize];
    if (!g_source->ReadSector(read->sector, raw)) {
        return -1;
    }
    std::memcpy(read->buffer, raw, read->size);
    return static_cast<int>(read->size);
}

struct CdlLoc {
    std::uint8_t minute, second, sector, track;
};

struct CdlFile {
    CdlLoc pos;
    std::uint32_t size;
    char name[16];
};

static_assert(sizeof(CdlFile) == 24);

std::uint8_t Bcd(std::uint32_t v) {
    return static_cast<std::uint8_t>((v / 10) << 4 | (v % 10));
}

}

namespace bof3 {
bool AttachDisc(DiscSource& source) {
    g_source = &source;
    if (const auto cue = source.Cue(); !cue.empty()) {
        const std::string path = cue.generic_string();
        if (Psyz_CdSetDiskPath(path.c_str()) == 0) {
            return true;
        }
        Log::Error("disc",
                   "cannot read the CUE sheet \"{}\"; check that its .bin files sit beside it",
                   path);
        return false;
    }
    Psyz_CdSetReadCB(ReadSector);
    return true;
}

bool ReadDiscSector(std::uint32_t lba, std::uint8_t* raw) {
    return g_source && g_source->ReadSector(lba, raw);
}

void RouteCodeBytes(std::uint32_t begin, std::uint32_t end) {
    g_code_begin = begin;
    g_code_end = end;
}

void DeliverCdSectors() {
    using Clock = std::chrono::steady_clock;
    static Clock::time_point last = Clock::now();
    static double budget = 0.0;

    Clock::time_point now = Clock::now();
    budget += std::chrono::duration<double>(now - last).count() * kSectorsPerSecond;
    last = now;
    budget = std::min<double>(budget, kMaxSectorsPerCall);

    while (budget >= 1.0) {
        CdlCB ready = CdReadyCallback(nullptr);
        CdReadyCallback(ready);
        unsigned char result[8] = {};
        if (!ready || CdReady(1, result) != kCdlDataReady) {
            budget = 0.0;
            return;
        }
        budget -= 1.0;
        ready(kCdlDataReady, result);
    }
}

}

extern "C" {
int CdGetSector(void* madr, int size) {
    const auto begin = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(madr));
    const std::uint32_t end = begin + (static_cast<std::uint32_t>(size) * 4U);
    if (size <= 0 || std::cmp_greater(size, kSectorWords) || end <= g_code_begin ||
        g_code_end <= begin) {
        return psyz_CdGetSector(madr, size);
    }

    std::uint8_t sector[kSectorWords * 4U];
    const int ok = psyz_CdGetSector(sector, size);
    const std::uint32_t code_begin = std::max(begin, g_code_begin);
    const std::uint32_t code_end = std::min(end, g_code_end);
    auto* ram = static_cast<std::uint8_t*>(madr);
    std::memcpy(ram, sector, code_begin - begin);
    bof3::SaveRetailCode(code_begin, sector + (code_begin - begin), code_end - code_begin);
    std::memcpy(ram + (code_end - begin), sector + (code_end - begin), end - code_end);
    return ok;
}

CdlFile* CdSearchFile(CdlFile* fp, char* name) {
    auto file = g_source ? g_source->Find(name) : std::nullopt;
    if (!file) {
        return nullptr;
    }
    std::uint32_t frames = file->lba + 150;
    fp->pos = {Bcd(frames / (60 * 75)), Bcd(frames / 75 % 60), Bcd(frames % 75), 0};
    fp->size = file->size;
    std::strncpy(fp->name, name, sizeof(fp->name) - 1);
    fp->name[sizeof(fp->name) - 1] = 0;
    return fp;
}
}
