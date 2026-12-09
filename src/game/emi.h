#pragma once

#include "machine/ui_skin.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace psx
{
class IDiscSource;
}

namespace engine
{
class OverlayRegistry;
struct ProgramImage;
}

namespace bof3
{

struct EmiLoaderBindings
{
    const char* exe_image_name = nullptr;
    const std::uint32_t* slot_lbas = nullptr;
    std::size_t slot_count = 0;
    std::uint32_t* step = nullptr;
};

class EmiLoader
{
public:
    bool Install(engine::OverlayRegistry& registry, psx::IDiscSource& disc,
                 const EmiLoaderBindings& bindings);
    void ResetPending();
    int OnLoadEntry(std::uint32_t load_arg, std::uint32_t first_word, std::uint32_t bytes_left);

    static EmiLoader* Active() noexcept;
    static EmiLoader* SetActive(EmiLoader* loader) noexcept;

private:
    void ForgetClamped(std::uint32_t destination, std::uint32_t size) const;

    engine::OverlayRegistry* m_registry = nullptr;
    EmiLoaderBindings m_bindings{};
    const engine::ProgramImage* m_entry_image = nullptr;
};

bool InstallEmiLoader(engine::OverlayRegistry& registry, psx::IDiscSource& disc,
                      const EmiLoaderBindings& bindings);
void ResetEmiPending();

struct EmiTocEntry
{
    std::uint32_t size = 0U;
    std::uint32_t load_arg = 0U;
    std::uint32_t first_word = 0U;
    std::uint16_t type = 0U;
    std::uint32_t data_offset = 0U;
};

[[nodiscard]] bool ParseEmiToc(std::span<const std::uint8_t> archive,
                               std::vector<EmiTocEntry>& out_entries);
[[nodiscard]] bool BakeFirstEmiSkin(std::span<const std::uint8_t> first_emi,
                                    engine::BakedUiSkin& out);
[[nodiscard]] bool BakeBof3UiSkin(std::span<const std::uint8_t> first_emi,
                                  std::span<const std::uint8_t> start_emi,
                                  engine::BakedUiSkin& out);
[[nodiscard]] const engine::IUiSkinProvider& Bof3UiSkinProvider();

} // namespace bof3
