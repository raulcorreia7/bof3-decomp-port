#include "program_loader.h"

#include "core/address_space.h"
#include "core/call_hooks.h"
#include "core/log.h"
#include "core/overlay_registry.h"
#include "disc/disc_source.h"
#include "game/interface.h"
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

namespace {
constexpr const char* kCopyHandler = "EMI_LoadToRam";
constexpr std::size_t kCopyEntryType = 0;
constexpr std::size_t kCompressedEntryTypes[] = {1, 2};
constexpr std::size_t kSectorUserOffset = 24;
constexpr std::size_t kEmiHeaderSize = 16;
constexpr std::size_t kEmiMagicOffset = 8;
constexpr std::string_view kEmiMagic = "MATH_TBL";
constexpr std::size_t kEmiEntrySize = 16;
constexpr std::size_t kEmiSizeOffset = 0;
constexpr std::size_t kEmiLoadArgOffset = 4;
constexpr std::size_t kEmiFirstWordOffset = 8;
constexpr std::size_t kEmiTypeOffset = 12;

bof3::OverlayRegistry* g_registry;
const bof3::GameInterface* g_game;
const bof3::ProgramImage* g_entry_image;

std::uint16_t ReadLe16(const std::uint8_t* data) {
    std::uint16_t value = 0;
    std::memcpy(&value, data, sizeof(value));
    return value;
}

std::uint32_t ReadLe32(const std::uint8_t* data) {
    std::uint32_t value = 0;
    std::memcpy(&value, data, sizeof(value));
    return value;
}

void ForgetClamped(std::uint32_t destination, std::uint32_t size) {
    constexpr std::uint64_t kRamEnd = static_cast<std::uint64_t>(bof3::kRamBase) + bof3::kRamSize;
    if (destination < bof3::kRamBase || destination >= kRamEnd || size == 0) {
        return;
    }
    const std::uint64_t end =
        std::min<std::uint64_t>(static_cast<std::uint64_t>(destination) + size, kRamEnd);
    g_registry->ForgetOverlapping(destination, static_cast<std::uint32_t>(end));
}

bool TransferCoversCode(const bof3::ProgramImage& image, std::uint32_t destination,
                        std::uint32_t size) {
    if (!image.HasCodeRange()) {
        return true;
    }
    const std::uint64_t end = static_cast<std::uint64_t>(destination) + size;
    return destination <= image.code_begin && static_cast<std::uint64_t>(image.code_end) <= end;
}

std::vector<std::uint8_t> ReadEmiToc(bof3::DiscSource& disc, std::string_view path) {
    const auto file = disc.Find(path);
    if (!file || file->size < kEmiHeaderSize) {
        return {};
    }
    std::array<std::uint8_t, bof3::kRawSectorSize> raw{};
    if (!disc.ReadSector(file->lba, raw.data())) {
        return {};
    }
    const std::uint8_t* header = raw.data() + kSectorUserOffset;
    if (std::memcmp(header + kEmiMagicOffset, kEmiMagic.data(), kEmiMagic.size()) != 0) {
        return {};
    }
    const std::uint64_t count = ReadLe32(header);
    const std::uint64_t needed = kEmiHeaderSize + (count * kEmiEntrySize);
    if (needed > file->size) {
        return {};
    }
    const auto sectors =
        static_cast<std::size_t>((needed + bof3::kSectorSize - 1) / bof3::kSectorSize);
    std::vector<std::uint8_t> toc(sectors * bof3::kSectorSize);
    std::memcpy(toc.data(), header, bof3::kSectorSize);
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
    if (*g_game->emi_step == 0) {
        g_entry_image = nullptr;
        const std::uint32_t destination = *g_game->emi_load_arg;
        const std::uint32_t bytes = *g_game->emi_bytes_left;
        ForgetClamped(destination, bytes);
        if (const bof3::ProgramImage* candidate =
                g_registry->Find(destination, *g_game->emi_first_word)) {
            if (TransferCoversCode(*candidate, destination, bytes)) {
                g_entry_image = candidate;
            } else {
                bof3::Log::Warn("game",
                                "skipping overlay \"{}\" at 0x{:08X}: transfer size 0x{:X} does "
                                "not cover code [0x{:08X}, 0x{:08X})",
                                candidate->name, destination, bytes, candidate->code_begin,
                                candidate->code_end);
            }
        }
    }

    if (g_entry_image) {
        bof3::RouteCodeBytes(g_entry_image->code_begin, g_entry_image->code_end);
    }
    g_game->emi_load_to_ram();
    bof3::RouteCodeBytes(0, 0);

    if (g_entry_image && *g_game->emi_bytes_left == 0) {
        g_registry->Activate(*g_entry_image);
        g_entry_image = nullptr;
        bof3::observe::OnImagesChanged(*g_registry);
    }
}

extern "C" void Port_EmiLoadCompressed() {
    if (*g_game->emi_step == 0) {
        g_entry_image = nullptr;
        ForgetClamped(*g_game->emi_load_arg, *g_game->emi_first_word);
    }
    g_game->emi_load_compressed();
}

namespace {
long RunProgram(const bof3::ExecHeader& header) {
    const bof3::ProgramImage* image = g_registry->FindProgram(header.key[0], header.pc0);
    if (!image || std::string_view(image->name) != g_game->logo_image_name ||
        !bof3::AttachedDisc()) {
        std::fprintf(stderr, "bof3: Exec of 0x%08X: no native replacement for that program\n",
                     header.pc0);
        return 0;
    }
    const bof3::LogoMovieSpec spec{
        .path = g_game->logo_movie_path,
        .sectors = g_game->logo_movie_sectors,
        .is_pal = g_game->is_pal != 0,
    };
    return bof3::PlayLogoMovie(*bof3::AttachedDisc(), spec) ? 1 : 0;
}

void ResolveOneImage(bof3::OverlayRegistry& registry, bof3::DiscSource& disc,
                     std::unordered_map<std::string, std::vector<std::uint8_t>>& tocs,
                     std::size_t index, const bof3::ProgramImage& image) {
    if (image.first_word != 0 || !image.disc_id || image.disc_id[0] == '\0') {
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
        const std::uint32_t entry_size = ReadLe32(row + kEmiSizeOffset);
        const std::uint32_t load_arg = ReadLe32(row + kEmiLoadArgOffset);
        const std::uint32_t first_word = ReadLe32(row + kEmiFirstWordOffset);
        const std::uint16_t type = ReadLe16(row + kEmiTypeOffset);
        if (type != kCopyEntryType || first_word == 0 ||
            (image.destination != 0 && load_arg != image.destination) ||
            !TransferCoversCode(image, load_arg, entry_size)) {
            bof3::Log::Warn(
                "game",
                "ignoring mismatched TOC entry {} for \"{}\": type={}, load=0x{:08X}, size=0x{:X}",
                disc_id, image.name, type, load_arg, entry_size);
            return;
        }
        registry.SetIdentity(index, load_arg, first_word);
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

bool InstallProgramLoader(OverlayRegistry& registry, const GameInterface& game) {
    g_registry = &registry;
    g_game = &game;
    const ProgramImage* exe = registry.Named(game.exe_image_name);
    if (!exe) {
        Log::Error("game", "the image table has no \"{}\"; this is not the supported disc version",
                   game.exe_image_name);
        return false;
    }
    const auto handler = std::ranges::find_if(exe->functions, [](const ImageFunction& f) {
        return std::string_view(f.name) == kCopyHandler;
    });
    if (handler == exe->functions.end()) {
        Log::Error("game", R"("{}" has no "{}" function; this is not the supported disc version)",
                   game.exe_image_name, kCopyHandler);
        return false;
    }

    for (const ImageFunction& f : exe->functions) {
        SaveRetailCode(f.address, HostPointer(f.address), f.size);
    }
    registry.Activate(*exe);
    const auto copy_handler = reinterpret_cast<std::uintptr_t>(&Port_EmiLoadToRam);
    WriteHook(handler->address, handler->size, reinterpret_cast<const void*>(copy_handler));
#if UINTPTR_MAX == 0xFFFFFFFFu
    game.emi_entry_types[kCopyEntryType] = static_cast<std::uint32_t>(copy_handler);
    for (const std::size_t type : kCompressedEntryTypes) {
        game.emi_entry_types[type] =
            static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(&Port_EmiLoadCompressed));
    }
#else
    game.emi_entry_types[kCopyEntryType] = handler->address;
    const auto lz_handler = std::ranges::find_if(exe->functions, [](const ImageFunction& f) {
        return std::string_view(f.name) == "EMI_LoadCompressed";
    });
    if (lz_handler != exe->functions.end()) {
        BindNativeFunction(lz_handler->address,
                           reinterpret_cast<const void*>(&Port_EmiLoadCompressed));
        for (const std::size_t type : kCompressedEntryTypes) {
            game.emi_entry_types[type] = lz_handler->address;
        }
    }
#endif
    SetProgramRunner(RunProgram);
    observe::OnImagesChanged(registry);
    return true;
}

}
