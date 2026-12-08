#include "program_loader.h"

#include "app/overlay_registry.h"
#include "base/endian.h"
#include "base/log.h"
#include "base/platform.h"
#include "game/images.h"
#include "game/interface.h"
#include "psx/address_space.h"
#include "psx/call_hooks.h"
#include "psx/cd.h"
#include "psx/disc_source.h"
#include "psx/kernel.h"
#include "psx/movie.h"

#include "observe.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_map>
#include <vector>

namespace
{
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

struct LoaderState
{
    bof3::OverlayRegistry* registry = nullptr;
    const bof3::GameInterface* game = nullptr;
    const bof3::ProgramImage* entry_image = nullptr;
    const bof3::ProgramImage* exe_image = nullptr;
    const bof3::ImageFunction* copy_fn = nullptr;
};

LoaderState s_loader;

class ScopedExecGuard
{
public:
    ScopedExecGuard(bof3::OverlayRegistry& registry, std::uint32_t image_index)
        : m_registry(registry)
    {
        m_registry.SetActiveExecImage(image_index);
    }

    ~ScopedExecGuard() { m_registry.SetActiveExecImage(std::nullopt); }

    ScopedExecGuard(const ScopedExecGuard&) = delete;
    ScopedExecGuard& operator=(const ScopedExecGuard&) = delete;

private:
    bof3::OverlayRegistry& m_registry;
};

struct EmiTocRow
{
    std::uint32_t size = 0;
    std::uint32_t load_arg = 0;
    std::uint32_t first_word = 0;
    std::uint16_t type = 0;
};

void ForgetClamped(std::uint32_t destination, std::uint32_t size)
{
    constexpr std::uint64_t kRamEnd = static_cast<std::uint64_t>(bof3::kRamBase) + bof3::kRamSize;
    if (destination < bof3::kRamBase || destination >= kRamEnd || size == 0)
    {
        return;
    }
    const std::uint64_t end =
        std::min<std::uint64_t>(static_cast<std::uint64_t>(destination) + size, kRamEnd);
    s_loader.registry->ForgetOverlapping(destination, static_cast<std::uint32_t>(end));
}

bool TransferCoversCode(const bof3::ProgramImage& image, std::uint32_t destination,
                        std::uint32_t size)
{
    if (!image.HasCodeRange())
    {
        return true;
    }
    const std::uint64_t end = static_cast<std::uint64_t>(destination) + size;
    return destination <= image.code_begin && static_cast<std::uint64_t>(image.code_end) <= end;
}

std::vector<std::uint8_t> ReadEmiToc(bof3::DiscSource& disc, std::string_view path)
{
    const auto file = disc.Find(path);
    if (!file || file->size < kEmiHeaderSize)
    {
        return {};
    }
    std::array<std::uint8_t, bof3::kRawSectorSize> raw{};
    if (!disc.ReadSector(file->lba, raw.data()))
    {
        return {};
    }
    const std::uint8_t* header = raw.data() + kSectorUserOffset;
    if (std::memcmp(header + kEmiMagicOffset, kEmiMagic.data(), kEmiMagic.size()) != 0)
    {
        return {};
    }
    const std::uint64_t count = bof3::ReadLe32(header);
    const std::uint64_t needed = kEmiHeaderSize + (count * kEmiEntrySize);
    if (needed > file->size)
    {
        return {};
    }
    const auto sectors =
        static_cast<std::size_t>((needed + bof3::kSectorSize - 1) / bof3::kSectorSize);
    std::vector<std::uint8_t> toc(sectors * bof3::kSectorSize);
    std::memcpy(toc.data(), header, bof3::kSectorSize);
    for (std::size_t s = 1; s < sectors; ++s)
    {
        if (!disc.ReadSector(file->lba + static_cast<std::uint32_t>(s), raw.data()))
        {
            return {};
        }
        std::memcpy(toc.data() + (s * bof3::kSectorSize), raw.data() + kSectorUserOffset,
                    bof3::kSectorSize);
    }
    return toc;
}

std::optional<EmiTocRow> ReadTocRow(const std::vector<std::uint8_t>& toc, std::size_t entry)
{
    const std::size_t offset = kEmiHeaderSize + (entry * kEmiEntrySize);
    if (offset + kEmiEntrySize > toc.size())
    {
        return std::nullopt;
    }
    const std::uint8_t* row = toc.data() + offset;
    return EmiTocRow{
        .size = bof3::ReadLe32(row + kEmiSizeOffset),
        .load_arg = bof3::ReadLe32(row + kEmiLoadArgOffset),
        .first_word = bof3::ReadLe32(row + kEmiFirstWordOffset),
        .type = bof3::ReadLe16(row + kEmiTypeOffset),
    };
}

}

// NOLINTBEGIN(readability-identifier-naming)
extern "C" void bof3_emi_load_to_ram()
{
    if (*s_loader.game->emi_step == 0)
    {
        s_loader.entry_image = nullptr;
        s_loader.registry->SetPendingTransferImage(std::nullopt);
        const std::uint32_t destination = *s_loader.game->emi_load_arg;
        const std::uint32_t bytes = *s_loader.game->emi_bytes_left;
        ForgetClamped(destination, bytes);
        if (const bof3::ProgramImage* candidate =
                s_loader.registry->Find(destination, *s_loader.game->emi_first_word))
        {
            if (TransferCoversCode(*candidate, destination, bytes))
            {
                s_loader.entry_image = candidate;
                s_loader.registry->SetPendingTransferImage(
                    s_loader.registry->ImageIndex(*candidate));
            }
            else
            {
                bof3::Log::Warn("game",
                                "skipping overlay \"{}\" at 0x{:08X}: transfer size 0x{:X} does "
                                "not cover code [0x{:08X}, 0x{:08X})",
                                candidate->name, destination, bytes, candidate->code_begin,
                                candidate->code_end);
            }
        }
    }

    if (s_loader.entry_image != nullptr)
    {
        bof3::RouteCodeBytes(s_loader.entry_image->code_begin, s_loader.entry_image->code_end);
    }
    s_loader.game->emi_load_to_ram();
    bof3::RouteCodeBytes(0, 0);

    if (s_loader.entry_image != nullptr && *s_loader.game->emi_bytes_left == 0)
    {
        s_loader.registry->Activate(*s_loader.entry_image);
        s_loader.entry_image = nullptr;
        s_loader.registry->SetPendingTransferImage(std::nullopt);
        bof3::ObserveImagesChanged(*s_loader.registry);
    }
}

extern "C" void bof3_emi_load_compressed()
{
    if (*s_loader.game->emi_step == 0)
    {
        s_loader.entry_image = nullptr;
        s_loader.registry->SetPendingTransferImage(std::nullopt);
        ForgetClamped(*s_loader.game->emi_load_arg, *s_loader.game->emi_first_word);
    }
    s_loader.game->emi_load_compressed();
}

// NOLINTEND(readability-identifier-naming)

namespace
{
std::int32_t RunProgram(const bof3::ExecHeader& header)
{
    const bof3::ProgramImage* image = s_loader.registry->FindProgram(header.key[0], header.pc0);
    if (image == nullptr || std::string_view(image->name) != s_loader.game->logo_image_name ||
        bof3::AttachedDisc() == nullptr)
    {
        std::fprintf(stderr, "bof3: Exec of 0x%08X: no native replacement for that program\n",
                     header.pc0);
        return 0;
    }
    const auto image_index =
        s_loader.registry->ImageIndex(*image).value_or(bof3::OverlayRegistry::kNoExecImage);
    const ScopedExecGuard exec_guard(*s_loader.registry, image_index);
    const bof3::LogoMovieSpec spec{
        .path = s_loader.game->logo_movie_path,
        .sectors = s_loader.game->logo_movie_sectors,
        .is_pal = s_loader.game->is_pal != 0,
    };
    return bof3::PlayLogoMovie(*bof3::AttachedDisc(), spec) ? 1 : 0;
}

void ResolveDirectImage(bof3::OverlayRegistry& registry, bof3::DiscSource& disc, std::size_t index,
                        const bof3::ProgramImage& image, std::string_view disc_id)
{
    const auto file = disc.Find(disc_id);
    std::array<std::uint8_t, bof3::kRawSectorSize> raw{};
    if (file && disc.ReadSector(file->lba, raw.data()))
    {
        registry.SetIdentity(index, image.destination,
                             bof3::ReadLe32(raw.data() + kSectorUserOffset));
    }
}

void ResolveArchiveImage(bof3::OverlayRegistry& registry, bof3::DiscSource& disc,
                         std::unordered_map<std::string, std::vector<std::uint8_t>>& tocs,
                         std::size_t index, const bof3::ProgramImage& image,
                         std::string_view disc_id, std::size_t hash)
{
    std::size_t entry = 0;
    const auto suffix = disc_id.substr(hash + 1);
    const auto [ptr, ec] = std::from_chars(suffix.data(), suffix.data() + suffix.size(), entry);
    if (ec != std::errc{} || ptr != suffix.data() + suffix.size())
    {
        return;
    }
    const std::string archive(disc_id.substr(0, hash));
    auto [it, inserted] = tocs.emplace(archive, std::vector<std::uint8_t>{});
    if (inserted)
    {
        it->second = ReadEmiToc(disc, archive);
    }
    const auto row = ReadTocRow(it->second, entry);
    if (!row)
    {
        return;
    }
    if (row->type != kCopyEntryType || row->first_word == 0 ||
        (image.destination != 0 && row->load_arg != image.destination) ||
        !TransferCoversCode(image, row->load_arg, row->size))
    {
        bof3::Log::Warn(
            "game",
            "ignoring mismatched TOC entry {} for \"{}\": type={}, load=0x{:08X}, size=0x{:X}",
            disc_id, image.name, row->type, row->load_arg, row->size);
        return;
    }
    registry.SetIdentity(index, row->load_arg, row->first_word);
}

void ResolveOneImage(bof3::OverlayRegistry& registry, bof3::DiscSource& disc,
                     std::unordered_map<std::string, std::vector<std::uint8_t>>& tocs,
                     std::size_t index, const bof3::ProgramImage& image)
{
    if (image.first_word != 0 || image.disc_id == nullptr || image.disc_id[0] == '\0')
    {
        return;
    }
    const std::string_view disc_id = image.disc_id;
    const std::size_t hash = disc_id.find('#');
    if (hash == std::string_view::npos)
    {
        ResolveDirectImage(registry, disc, index, image, disc_id);
        return;
    }
    ResolveArchiveImage(registry, disc, tocs, index, image, disc_id, hash);
}

void BindEmiHandlers(const bof3::ProgramImage& exe, const bof3::GameInterface& game,
                     const bof3::ImageFunction& copy_fn)
{
    const auto copy_handler = reinterpret_cast<std::uintptr_t>(&bof3_emi_load_to_ram);
    bof3::WriteHook(copy_fn.address, copy_fn.size, reinterpret_cast<const void*>(copy_handler));
#if BOF3_PTR32
    (void)exe;
    game.emi_entry_types[kCopyEntryType] = static_cast<std::uint32_t>(copy_handler);
    for (const std::size_t type : kCompressedEntryTypes)
    {
        game.emi_entry_types[type] =
            static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(&bof3_emi_load_compressed));
    }
#else
    game.emi_entry_types[kCopyEntryType] = copy_fn.address;
    const auto lz_handler =
        std::ranges::find_if(exe.functions, [](const bof3::ImageFunction& f)
                             { return std::string_view(f.name) == "EMI_LoadCompressed"; });
    if (lz_handler != exe.functions.end())
    {
        bof3::BindNativeFunction(lz_handler->address,
                                 reinterpret_cast<const void*>(&bof3_emi_load_compressed));
        for (const std::size_t type : kCompressedEntryTypes)
        {
            game.emi_entry_types[type] = lz_handler->address;
        }
    }
#endif
}

}

namespace bof3
{
void ResolveDiscImages(OverlayRegistry& registry, DiscSource& disc)
{
    std::unordered_map<std::string, std::vector<std::uint8_t>> tocs;
    const auto images = registry.All();
    for (std::size_t i = 0; i < images.size(); ++i)
    {
        ResolveOneImage(registry, disc, tocs, i, images[i]);
    }
}

bool InstallProgramLoader(OverlayRegistry& registry, const GameInterface& game)
{
    s_loader.registry = &registry;
    s_loader.game = &game;
    const ProgramImage* exe = registry.Named(game.exe_image_name);
    if (exe == nullptr)
    {
        Log::Error("game", "the image table has no \"{}\"; this is not the supported disc version",
                   game.exe_image_name);
        return false;
    }
    const auto handler = std::ranges::find_if(exe->functions, [](const ImageFunction& f)
                                              { return std::string_view(f.name) == kCopyHandler; });
    if (handler == exe->functions.end())
    {
        Log::Error("game", R"("{}" has no "{}" function; this is not the supported disc version)",
                   game.exe_image_name, kCopyHandler);
        return false;
    }

    s_loader.exe_image = exe;
    s_loader.copy_fn = &*handler;
    for (const ImageFunction& f : exe->functions)
    {
        SaveRetailCode(f.address, HostPointer(f.address), f.size);
    }
    registry.Activate(*exe);
    BindEmiHandlers(*exe, game, *handler);
    SetProgramRunner(RunProgram);
    ObserveImagesChanged(registry);
    return true;
}

void RebindEmiHandlers()
{
    if (s_loader.exe_image != nullptr && s_loader.game != nullptr && s_loader.copy_fn != nullptr)
    {
        s_loader.entry_image = nullptr;
        if (s_loader.registry != nullptr)
        {
            s_loader.registry->SetPendingTransferImage(std::nullopt);
        }
        BindEmiHandlers(*s_loader.exe_image, *s_loader.game, *s_loader.copy_fn);
    }
}

}
