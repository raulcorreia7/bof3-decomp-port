#include "program_loader.h"

#include "core/address_space.h"
#include "core/call_hooks.h"
#include "core/log.h"
#include "core/overlay_registry.h"
#include "disc/disc_source.h"
#include "sdk/cd.h"
#include "sdk/kernel.h"
#include "sdk/movie.h"

#include "observe.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_map>
#include <vector>

extern "C" {
extern volatile std::uint32_t g_EmiBytesLeft;
extern volatile std::uint32_t g_EmiLoadArg;
extern volatile std::uint32_t g_EmiFirstWord;
extern std::uint32_t g_EmiStep;
extern std::uint32_t g_EmiEntryTypes[];
void EMI_LoadToRam(void);
void EMI_LoadCompressed(void);
}

namespace {
constexpr const char* kExecutable = "exe/slus_004_22";
constexpr const char* kLogoProgram = "exe/logo";
constexpr const char* kCopyHandler = "EMI_LoadToRam";
constexpr std::size_t kCopyEntryType = 0;
constexpr std::size_t kCompressedEntryTypes[] = {1, 2};
constexpr std::size_t kSectorUserOffset = 24;
constexpr std::size_t kEmiHeaderSize = 16;
constexpr std::size_t kEmiEntrySize = 16;
constexpr std::size_t kEmiLoadArgOffset = 4;
constexpr std::size_t kEmiFirstWordOffset = 8;

bof3::OverlayRegistry* g_registry;
const bof3::ProgramImage* g_entry_image;

std::uint32_t ReadLe32(const std::uint8_t* data) {
    std::uint32_t value = 0;
    std::memcpy(&value, data, sizeof(value));
    return value;
}

std::vector<std::uint8_t> ReadEmiToc(bof3::DiscSource& disc, std::string_view path) {
    const auto file = disc.Find(path);
    if (!file) {
        return {};
    }
    std::array<std::uint8_t, bof3::kRawSectorSize> raw{};
    if (!disc.ReadSector(file->lba, raw.data())) {
        return {};
    }
    const std::uint32_t count = ReadLe32(raw.data() + kSectorUserOffset);
    const std::size_t needed = kEmiHeaderSize + (static_cast<std::size_t>(count) * kEmiEntrySize);
    const std::size_t sectors = (needed + bof3::kSectorSize - 1) / bof3::kSectorSize;
    std::vector<std::uint8_t> toc(sectors * bof3::kSectorSize);
    std::memcpy(toc.data(), raw.data() + kSectorUserOffset, bof3::kSectorSize);
    for (std::size_t s = 1; s < sectors; ++s) {
        if (!disc.ReadSector(file->lba + static_cast<std::uint32_t>(s), raw.data())) {
            return {};
        }
        std::memcpy(toc.data() + (s * bof3::kSectorSize), raw.data() + kSectorUserOffset,
                    bof3::kSectorSize);
    }
    return toc;
}

}

extern "C" void Port_EmiLoadToRam() {
    if (g_EmiStep == 0) {
        const std::uint32_t destination = g_EmiLoadArg;
        g_registry->ForgetOverlapping(destination, destination + g_EmiBytesLeft);
        g_entry_image = g_registry->Find(destination, g_EmiFirstWord);
    }

    if (g_entry_image) {
        bof3::RouteCodeBytes(g_entry_image->code_begin, g_entry_image->code_end);
    }
    EMI_LoadToRam();
    bof3::RouteCodeBytes(0, 0);

    if (g_entry_image && g_EmiBytesLeft == 0) {
        g_registry->Activate(*g_entry_image);
        g_entry_image = nullptr;
        bof3::observe::OnImagesChanged(*g_registry);
    }
}

extern "C" void Port_EmiLoadCompressed() {
    if (g_EmiStep == 0) {
        const std::uint32_t destination = g_EmiLoadArg;
        g_registry->ForgetOverlapping(destination, destination + g_EmiFirstWord);
    }
    EMI_LoadCompressed();
}

namespace {
long RunProgram(const bof3::ExecHeader& header) {
    const bof3::ProgramImage* image = g_registry->FindProgram(header.key[0], header.pc0);
    if (!image || std::string_view(image->name) != kLogoProgram || !bof3::AttachedDisc()) {
        std::fprintf(stderr, "bof3: Exec of 0x%08X: no native replacement for that program\n",
                     header.pc0);
        return 0;
    }
    return bof3::PlayLogoMovie(*bof3::AttachedDisc()) ? 1 : 0;
}

void ResolveOneImage(bof3::OverlayRegistry& registry, bof3::DiscSource& disc,
                     std::unordered_map<std::string, std::vector<std::uint8_t>>& tocs,
                     std::size_t index, const bof3::ProgramImage& image) {
    if (!image.disc_id || image.disc_id[0] == '\0') {
        return;
    }
    const std::string_view disc_id = image.disc_id;
    const std::size_t hash = disc_id.find('#');
    if (hash == std::string_view::npos) {
        const auto file = disc.Find(disc_id);
        std::array<std::uint8_t, bof3::kRawSectorSize> raw{};
        if (file && disc.ReadSector(file->lba, raw.data())) {
            registry.SetIdentity(index, image.destination,
                                 ReadLe32(raw.data() + kSectorUserOffset));
        }
        return;
    }
    std::size_t entry = 0;
    const auto suffix = disc_id.substr(hash + 1);
    const auto [ptr, ec] = std::from_chars(suffix.data(), suffix.data() + suffix.size(), entry);
    if (ec != std::errc{} || ptr != suffix.data() + suffix.size()) {
        return;
    }
    const std::string archive(disc_id.substr(0, hash));
    auto [it, inserted] = tocs.emplace(archive, std::vector<std::uint8_t>{});
    if (inserted) {
        it->second = ReadEmiToc(disc, archive);
    }
    const std::size_t offset = kEmiHeaderSize + (entry * kEmiEntrySize);
    if (offset + kEmiEntrySize <= it->second.size()) {
        const std::uint8_t* row = it->second.data() + offset;
        registry.SetIdentity(index, ReadLe32(row + kEmiLoadArgOffset),
                             ReadLe32(row + kEmiFirstWordOffset));
    }
}

}

namespace bof3 {
void ResolveDiscImages(OverlayRegistry& registry, DiscSource& disc) {
    std::unordered_map<std::string, std::vector<std::uint8_t>> tocs;
    const auto images = registry.All();
    for (std::size_t i = 0; i < images.size(); ++i) {
        ResolveOneImage(registry, disc, tocs, i, images[i]);
    }
}

bool InstallProgramLoader(OverlayRegistry& registry) {
    g_registry = &registry;
    const ProgramImage* exe = registry.Named(kExecutable);
    if (!exe) {
        Log::Error("game", "the image table has no \"{}\"; this is not the supported disc version",
                   kExecutable);
        return false;
    }
    const auto handler = std::ranges::find_if(exe->functions, [](const ImageFunction& f) {
        return std::string_view(f.name) == kCopyHandler;
    });
    if (handler == exe->functions.end()) {
        Log::Error("game", R"("{}" has no "{}" function; this is not the supported disc version)",
                   kExecutable, kCopyHandler);
        return false;
    }

    for (const ImageFunction& f : exe->functions) {
        SaveRetailCode(f.address, HostPointer(f.address), f.size);
    }
    registry.Activate(*exe);
    const auto copy_handler = reinterpret_cast<std::uintptr_t>(&Port_EmiLoadToRam);
    WriteHook(handler->address, handler->size, reinterpret_cast<const void*>(copy_handler));
    g_EmiEntryTypes[kCopyEntryType] = static_cast<std::uint32_t>(copy_handler);
    for (const std::size_t type : kCompressedEntryTypes) {
        g_EmiEntryTypes[type] =
            static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(&Port_EmiLoadCompressed));
    }
    SetProgramRunner(RunProgram);
    observe::OnImagesChanged(registry);
    return true;
}

}
