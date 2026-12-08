#include "game/emi_loader.h"

#include "psx/address_space.h"
#include "psx/disc_source.h"

#include "core/endian.h"
#include "core/log.h"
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
constexpr std::size_t kCopyEntryType = 0;
constexpr std::size_t kSectorUserOffset = 24;
constexpr std::size_t kEmiHeaderSize = 16;
constexpr std::size_t kEmiMagicOffset = 8;
constexpr std::string_view kEmiMagic = "MATH_TBL";
constexpr std::size_t kEmiEntrySize = 16;
constexpr std::size_t kEmiSizeOffset = 0;
constexpr std::size_t kEmiLoadArgOffset = 4;
constexpr std::size_t kEmiFirstWordOffset = 8;
constexpr std::size_t kEmiTypeOffset = 12;
constexpr std::uint32_t kEmiSectorBytes = 0x800U;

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

std::vector<std::uint8_t> ReadEmiToc(psx::IDiscSource& disc, std::string_view path)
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

void ResolveDirectImage(engine::OverlayRegistry& registry, psx::IDiscSource& disc,
                        std::size_t index, const engine::ProgramImage& image,
                        std::string_view disc_id)
{
    const auto file = disc.Find(disc_id);
    std::array<std::uint8_t, psx::kRawSectorSize> raw{};
    if (file && disc.ReadSector(file->lba, raw.data()))
    {
        registry.SetIdentity(index, image.destination,
                             core::ReadLe32(raw.data() + kSectorUserOffset));
    }
}

void ResolveArchiveImage(engine::OverlayRegistry& registry, psx::IDiscSource& disc,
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

void ResolveOneImage(engine::OverlayRegistry& registry, psx::IDiscSource& disc,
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
extern "C" int Port_ActivateOverlay(std::uint32_t load_arg, std::uint32_t first_word,
                                    std::uint32_t bytes_left)
{
    if (bof3::EmiLoader* loader = bof3::EmiLoader::Active())
    {
        return loader->OnLoadEntry(load_arg, first_word, bytes_left);
    }
    return 0;
}

// NOLINTEND(readability-identifier-naming)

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

int EmiLoader::OnLoadEntry(std::uint32_t load_arg, std::uint32_t first_word,
                           std::uint32_t bytes_left)
{
    if (m_registry == nullptr || m_bindings.step == nullptr)
    {
        return 0;
    }
    if (*m_bindings.step == 0U)
    {
        m_entry_image = nullptr;
        m_registry->SetPendingTransferImage(std::nullopt);
        ForgetClamped(load_arg, bytes_left);
        if (const engine::ProgramImage* candidate = m_registry->Find(load_arg, first_word))
        {
            if (TransferCoversCode(*candidate, load_arg, bytes_left))
            {
                m_entry_image = candidate;
                m_registry->SetPendingTransferImage(m_registry->ImageIndex(*candidate));
            }
            else
            {
                core::Log::Warn("game",
                                "skipping overlay \"{}\" at 0x{:08X}: transfer size 0x{:X} does "
                                "not cover code [0x{:08X}, 0x{:08X})",
                                candidate->name, load_arg, bytes_left, candidate->code_begin,
                                candidate->code_end);
            }
        }
    }

    if (m_entry_image == nullptr)
    {
        return 0;
    }

    if (bytes_left <= kEmiSectorBytes)
    {
        m_registry->Activate(*m_entry_image);
        m_entry_image = nullptr;
        m_registry->SetPendingTransferImage(std::nullopt);
        m_registry->NotifyChanged();
    }
    // Let EMI_SectorCopy populate bof3_overlay_bss so overlay .rodata/.data tables
    // (strings, sprite runs, UI labels) stay intact alongside native C bindings.
    return 0;
}

bool EmiLoader::Install(engine::OverlayRegistry& registry, psx::IDiscSource& disc,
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

    SetActive(this);
    registry.Activate(*exe);
    registry.SetAfterRestore(&ResetEmiPending);
    registry.NotifyChanged();
    return true;
}

void EmiLoader::ResetPending()
{
    m_entry_image = nullptr;
    if (m_registry != nullptr)
    {
        m_registry->SetPendingTransferImage(std::nullopt);
    }
}

void ResolveEmiDiscImages(engine::OverlayRegistry& registry, psx::IDiscSource& disc)
{
    std::unordered_map<std::string, std::vector<std::uint8_t>> tocs;
    const auto images = registry.All();
    for (std::size_t i = 0; i < images.size(); ++i)
    {
        ResolveOneImage(registry, disc, tocs, i, images[i]);
    }
}

bool InstallEmiLoader(engine::OverlayRegistry& registry, psx::IDiscSource& disc,
                      const EmiLoaderBindings& bindings)
{
    return DefaultLoader().Install(registry, disc, bindings);
}

void ResetEmiPending()
{
    if (EmiLoader* loader = EmiLoader::Active())
    {
        loader->ResetPending();
    }
}

} // namespace bof3
