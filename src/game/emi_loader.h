#pragma once

#include <cstddef>
#include <cstdint>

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

void ResolveEmiDiscImages(engine::OverlayRegistry& registry, psx::IDiscSource& disc);
bool InstallEmiLoader(engine::OverlayRegistry& registry, psx::IDiscSource& disc,
                      const EmiLoaderBindings& bindings);
void ResetEmiPending();

} // namespace bof3
