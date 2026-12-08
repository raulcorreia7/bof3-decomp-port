#include "game/emi_loader.h"

#include "psx/address_space.h"
#include "psx/call_hooks.h"
#include "psx/cd.h"
#include "psx/disc_source.h"

#include "core/endian.h"
#include "core/log.h"
#include "core/platform.h"
#include "engine/images.h"
#include "engine/overlay_registry.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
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

bof3::EmiLoader* s_active_loader = nullptr;

bof3::EmiLoader& DefaultLoader()
{
    static bof3::EmiLoader s_default;
    return s_default;
}

struct EmiTocRow
{
    std::uint32_t size = 0;
    std::uint32_t load_arg = 0;
    std::uint32_t first_word = 0;
    std::uint16_t type = 0;
};

bool TransferCoversCode(const engine::ProgramImage& image, std::uint32_t destination,
                        std::uint32_t size)
{
    if (!image.HasCodeRange())
    {
        return true;
    }
    const std::uint64_t end = static_cast<std::uint64_t>(destination) + size;
    return destination <= image.code_begin && static_cast<std::uint64_t>(image.code_end) <= end;
}

std::vector<std::uint8_t> ReadEmiToc(psx::DiscSource& disc, std::string_view path)
{
    const auto file = disc.Find(path);
    if (!file || file->size < kEmiHeaderSize)
    {
        return {};
    }
    std::array<std::uint8_t, psx::kRawSectorSize> raw{};
    if (!disc.ReadSector(file->lba, raw.data()))
    {
        return {};
    }
    const std::uint8_t* header = raw.data() + kSectorUserOffset;
    if (std::memcmp(header + kEmiMagicOffset, kEmiMagic.data(), kEmiMagic.size()) != 0)
    {
        return {};
    }
    const std::uint64_t count = core::ReadLe32(header);
    const std::uint64_t needed = kEmiHeaderSize + (count * kEmiEntrySize);
    if (needed > file->size)
    {
        return {};
    }
    const auto sectors =
        static_cast<std::size_t>((needed + psx::kSectorSize - 1) / psx::kSectorSize);
    std::vector<std::uint8_t> toc(sectors * psx::kSectorSize);
    std::memcpy(toc.data(), header, psx::kSectorSize);
    for (std::size_t s = 1; s < sectors; ++s)
    {
        if (!disc.ReadSector(file->lba + static_cast<std::uint32_t>(s), raw.data()))
        {
            return {};
        }
        std::memcpy(toc.data() + (s * psx::kSectorSize), raw.data() + kSectorUserOffset,
                    psx::kSectorSize);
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
        .size = core::ReadLe32(row + kEmiSizeOffset),
        .load_arg = core::ReadLe32(row + kEmiLoadArgOffset),
        .first_word = core::ReadLe32(row + kEmiFirstWordOffset),
        .type = core::ReadLe16(row + kEmiTypeOffset),
    };
}

void ResolveDirectImage(engine::OverlayRegistry& registry, psx::DiscSource& disc, std::size_t index,
                        const engine::ProgramImage& image, std::string_view disc_id)
{
    const auto file = disc.Find(disc_id);
    std::array<std::uint8_t, psx::kRawSectorSize> raw{};
    if (file && disc.ReadSector(file->lba, raw.data()))
    {
        registry.SetIdentity(index, image.destination,
                             core::ReadLe32(raw.data() + kSectorUserOffset));
    }
}

void ResolveArchiveImage(engine::OverlayRegistry& registry, psx::DiscSource& disc,
                         std::unordered_map<std::string, std::vector<std::uint8_t>>& tocs,
                         std::size_t index, const engine::ProgramImage& image,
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
        core::Log::Warn(
            "game",
            "ignoring mismatched TOC entry {} for \"{}\": type={}, load=0x{:08X}, size=0x{:X}",
            disc_id, image.name, row->type, row->load_arg, row->size);
        return;
    }
    registry.SetIdentity(index, row->load_arg, row->first_word);
}

void ResolveOneImage(engine::OverlayRegistry& registry, psx::DiscSource& disc,
                     std::unordered_map<std::string, std::vector<std::uint8_t>>& tocs,
                     std::size_t index, const engine::ProgramImage& image)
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

} // namespace

// NOLINTBEGIN(readability-identifier-naming)
extern "C" void bof3_emi_load_to_ram()
{
    if (bof3::EmiLoader* loader = bof3::EmiLoader::Active())
    {
        loader->OnLoadToRam();
    }
}

extern "C" void bof3_emi_load_compressed()
{
    if (bof3::EmiLoader* loader = bof3::EmiLoader::Active())
    {
        loader->OnLoadCompressed();
    }
}

// NOLINTEND(readability-identifier-naming)

namespace
{
void BindEmiHandlers(const engine::ProgramImage& exe, const bof3::EmiLoaderBindings& bindings,
                     const engine::ImageFunction& copy_fn)
{
    const auto copy_handler = reinterpret_cast<std::uintptr_t>(&bof3_emi_load_to_ram);
    psx::WriteHook(copy_fn.address, copy_fn.size, reinterpret_cast<const void*>(copy_handler));
#if CORE_PTR32
    (void)exe;
    bindings.entry_types[kCopyEntryType] = static_cast<std::uint32_t>(copy_handler);
    for (const std::size_t type : kCompressedEntryTypes)
    {
        bindings.entry_types[type] =
            static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(&bof3_emi_load_compressed));
    }
#else
    bindings.entry_types[kCopyEntryType] = copy_fn.address;
    const auto lz_handler =
        std::ranges::find_if(exe.functions, [](const engine::ImageFunction& f)
                             { return std::string_view(f.name) == "EMI_LoadCompressed"; });
    if (lz_handler != exe.functions.end())
    {
        psx::BindNativeFunction(lz_handler->address,
                                reinterpret_cast<const void*>(&bof3_emi_load_compressed));
        for (const std::size_t type : kCompressedEntryTypes)
        {
            bindings.entry_types[type] = lz_handler->address;
        }
    }
#endif
}

} // namespace

namespace bof3
{

EmiLoader* EmiLoader::Active() noexcept
{
    return s_active_loader;
}

EmiLoader* EmiLoader::SetActive(EmiLoader* loader) noexcept
{
    EmiLoader* prev = s_active_loader;
    s_active_loader = loader;
    return prev;
}

void EmiLoader::ForgetClamped(std::uint32_t destination, std::uint32_t size) const
{
    constexpr std::uint64_t kRamEnd = static_cast<std::uint64_t>(psx::kRamBase) + psx::kRamSize;
    if (destination < psx::kRamBase || destination >= kRamEnd || size == 0 || m_registry == nullptr)
    {
        return;
    }
    const std::uint64_t end =
        std::min<std::uint64_t>(static_cast<std::uint64_t>(destination) + size, kRamEnd);
    m_registry->ForgetOverlapping(destination, static_cast<std::uint32_t>(end));
}

void EmiLoader::OnLoadToRam()
{
    if (*m_bindings.step == 0)
    {
        m_entry_image = nullptr;
        m_registry->SetPendingTransferImage(std::nullopt);
        const std::uint32_t destination = *m_bindings.load_arg;
        const std::uint32_t bytes = *m_bindings.bytes_left;
        ForgetClamped(destination, bytes);
        if (const engine::ProgramImage* candidate =
                m_registry->Find(destination, *m_bindings.first_word))
        {
            if (TransferCoversCode(*candidate, destination, bytes))
            {
                m_entry_image = candidate;
                m_registry->SetPendingTransferImage(m_registry->ImageIndex(*candidate));
            }
            else
            {
                core::Log::Warn("game",
                                "skipping overlay \"{}\" at 0x{:08X}: transfer size 0x{:X} does "
                                "not cover code [0x{:08X}, 0x{:08X})",
                                candidate->name, destination, bytes, candidate->code_begin,
                                candidate->code_end);
            }
        }
    }

    if (m_entry_image != nullptr)
    {
        psx::RouteCodeBytes(m_entry_image->code_begin, m_entry_image->code_end);
    }
    m_bindings.load_to_ram();
    psx::RouteCodeBytes(0, 0);

    if (m_entry_image != nullptr && *m_bindings.bytes_left == 0)
    {
        m_registry->Activate(*m_entry_image);
        m_entry_image = nullptr;
        m_registry->SetPendingTransferImage(std::nullopt);
        m_registry->NotifyChanged();
    }
}

void EmiLoader::OnLoadCompressed()
{
    if (*m_bindings.step == 0)
    {
        m_entry_image = nullptr;
        m_registry->SetPendingTransferImage(std::nullopt);
        ForgetClamped(*m_bindings.load_arg, *m_bindings.first_word);
    }
    m_bindings.load_compressed();
}

bool EmiLoader::Install(engine::OverlayRegistry& registry, psx::DiscSource& disc,
                        const EmiLoaderBindings& bindings)
{
    disc.BindSlotLbas({bindings.slot_lbas, bindings.slot_count});
    ResolveEmiDiscImages(registry, disc);

    m_registry = &registry;
    m_bindings = bindings;
    const engine::ProgramImage* exe = registry.Named(bindings.exe_image_name);
    if (exe == nullptr)
    {
        core::Log::Error("game",
                         "the image table has no \"{}\"; this is not the supported disc version",
                         bindings.exe_image_name);
        return false;
    }
    const auto handler = std::ranges::find_if(exe->functions, [](const engine::ImageFunction& f)
                                              { return std::string_view(f.name) == kCopyHandler; });
    if (handler == exe->functions.end())
    {
        core::Log::Error("game",
                         R"("{}" has no "{}" function; this is not the supported disc version)",
                         bindings.exe_image_name, kCopyHandler);
        return false;
    }

    m_exe_image = exe;
    m_copy_fn = &*handler;
    SetActive(this);
    for (const engine::ImageFunction& f : exe->functions)
    {
        psx::SaveRetailCode(f.address, psx::HostPointer(f.address), f.size);
    }
    registry.Activate(*exe);
    BindEmiHandlers(*exe, bindings, *handler);
    registry.SetAfterRestore(&RebindEmiHandlers);
    registry.NotifyChanged();
    return true;
}

void EmiLoader::RebindHandlers()
{
    if (m_exe_image != nullptr && m_bindings.entry_types != nullptr && m_copy_fn != nullptr)
    {
        m_entry_image = nullptr;
        if (m_registry != nullptr)
        {
            m_registry->SetPendingTransferImage(std::nullopt);
        }
        BindEmiHandlers(*m_exe_image, m_bindings, *m_copy_fn);
    }
}

void ResolveEmiDiscImages(engine::OverlayRegistry& registry, psx::DiscSource& disc)
{
    std::unordered_map<std::string, std::vector<std::uint8_t>> tocs;
    const auto images = registry.All();
    for (std::size_t i = 0; i < images.size(); ++i)
    {
        ResolveOneImage(registry, disc, tocs, i, images[i]);
    }
}

bool InstallEmiLoader(engine::OverlayRegistry& registry, psx::DiscSource& disc,
                      const EmiLoaderBindings& bindings)
{
    return DefaultLoader().Install(registry, disc, bindings);
}

void RebindEmiHandlers()
{
    if (EmiLoader* loader = EmiLoader::Active())
    {
        loader->RebindHandlers();
    }
}

} // namespace bof3
