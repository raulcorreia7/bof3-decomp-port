#include "psx/cd.h"

#include "psx/address_space.h"
#include "psx/call_hooks.h"
#include "psx/disc_source.h"

#include "cd_drive.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <utility>

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    int psyz_CdGetSector(void* madr, int size);
}

// NOLINTEND(readability-identifier-naming)

namespace
{
constexpr std::uint32_t kSectorWords = 0x200U;
constexpr std::uint32_t kWordBytes = 4U;
constexpr std::size_t kCdFileNameBytes = 16;
constexpr std::size_t kCdFileStructBytes = 24;
constexpr std::uint32_t kDecimalBase = 10;
constexpr unsigned kBcdHighShift = 4U;
constexpr std::uint32_t kLeadInFrames = 150;
constexpr std::uint32_t kFramesPerSecond = 75;
constexpr std::uint32_t kSecondsPerMinute = 60;

bof3::DiscSource* s_source = nullptr;
std::uint32_t s_code_begin = 0;
std::uint32_t s_code_end = 0;

struct CdlFile
{
    CdlLOC pos;
    std::uint32_t size;
    char name[kCdFileNameBytes];
};

static_assert(sizeof(CdlFile) == kCdFileStructBytes);

std::uint8_t Bcd(std::uint32_t v)
{
    return static_cast<std::uint8_t>(((v / kDecimalBase) << kBcdHighShift) | (v % kDecimalBase));
}

}

namespace bof3
{
bool AttachDisc(DiscSource& source)
{
    s_source = &source;
    AttachDiscDrive(source);
    return true;
}

DiscSource* AttachedDisc()
{
    return s_source;
}

void RouteCodeBytes(std::uint32_t begin, std::uint32_t end)
{
    s_code_begin = begin;
    s_code_end = end;
}

}

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    int CdGetSector(void* madr, int size)
    {
        const std::uint32_t begin = bof3::GuestAddress(madr);
        const std::uint32_t end = begin + (static_cast<std::uint32_t>(size) * kWordBytes);
        if (size <= 0 || std::cmp_greater(size, kSectorWords) || end <= s_code_begin ||
            s_code_end <= begin)
        {
            return psyz_CdGetSector(madr, size);
        }

        std::array<std::uint8_t, kSectorWords * kWordBytes> sector{};
        const int ok = psyz_CdGetSector(sector.data(), size);
        const std::uint32_t code_begin = std::max(begin, s_code_begin);
        const std::uint32_t code_end = std::min(end, s_code_end);
        auto* ram = static_cast<std::uint8_t*>(madr);
        std::memcpy(ram, sector.data(), code_begin - begin);
        bof3::SaveRetailCode(code_begin, sector.data() + (code_begin - begin),
                             code_end - code_begin);
        std::memcpy(ram + (code_end - begin), sector.data() + (code_end - begin), end - code_end);
        return ok;
    }

    CdlFile* CdSearchFile(CdlFile* fp, char* name)
    {
        const auto file = s_source != nullptr ? s_source->Find(name) : std::nullopt;
        if (!file)
        {
            return nullptr;
        }
        const std::uint32_t frames = file->lba + kLeadInFrames;
        fp->pos = {Bcd(frames / (kSecondsPerMinute * kFramesPerSecond)),
                   Bcd(frames / kFramesPerSecond % kSecondsPerMinute),
                   Bcd(frames % kFramesPerSecond), 0};
        fp->size = file->size;
        std::strncpy(fp->name, name, sizeof(fp->name) - 1);
        fp->name[sizeof(fp->name) - 1] = 0;
        return fp;
    }
}
// NOLINTEND(readability-identifier-naming)
