#include "game/emi_loader.h"

#include "psx/address_space.h"
#include "psx/disc_source.h"

#include "core/log.h"
#include "engine/images.h"
#include "engine/overlay_registry.h"

#include <algorithm>
#include <cstdint>
#include <optional>

namespace
{
constexpr std::uint32_t kEmiSectorBytes = 0x800U;

bof3::EmiLoader* s_active_loader = nullptr;

bof3::EmiLoader& DefaultLoader()
{
    static bof3::EmiLoader s_default;
    return s_default;
}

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
    return 0;
}

bool EmiLoader::Install(engine::OverlayRegistry& registry, psx::IDiscSource& disc,
                        const EmiLoaderBindings& bindings)
{
    disc.BindSlotLbas({bindings.slot_lbas, bindings.slot_count});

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
