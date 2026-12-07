#include "sdk/cd.h"

#include "core/call_hooks.h"
#include "disc/disc_source.h"

#include "cd_drive.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <optional>
#include <string>
#include <utility>

extern "C" {
int psyz_CdGetSector(void* madr, int size);
}

namespace {
constexpr std::uint32_t kSectorWords = 0x200U;

bof3::DiscSource* g_source;

std::uint32_t g_code_begin;
std::uint32_t g_code_end;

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
    AttachDiscDrive(source);
    return true;
}

bool ReadDiscSector(std::uint32_t lba, std::uint8_t* raw) {
    return g_source && g_source->ReadSector(lba, raw);
}

DiscSource* AttachedDisc() {
    return g_source;
}

void RouteCodeBytes(std::uint32_t begin, std::uint32_t end) {
    g_code_begin = begin;
    g_code_end = end;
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
