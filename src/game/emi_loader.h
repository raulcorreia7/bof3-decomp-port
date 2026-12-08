#pragma once

#include <cstddef>
#include <cstdint>

namespace psx
{
class DiscSource;
}

namespace engine
{
struct ImageFunction;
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
    volatile std::uint32_t* bytes_left = nullptr;
    volatile std::uint32_t* load_arg = nullptr;
    volatile std::uint32_t* first_word = nullptr;
    std::uint32_t* step = nullptr;
    std::uint32_t* entry_types = nullptr;
    void (*load_to_ram)() = nullptr;
    void (*load_compressed)() = nullptr;
};

class EmiLoader
{
public:
    bool Install(engine::OverlayRegistry& registry, psx::DiscSource& disc,
                 const EmiLoaderBindings& bindings);
    void RebindHandlers();
    void OnLoadToRam();
    void OnLoadCompressed();

    static EmiLoader* Active() noexcept;
    static EmiLoader* SetActive(EmiLoader* loader) noexcept;

private:
    void ForgetClamped(std::uint32_t destination, std::uint32_t size) const;

    engine::OverlayRegistry* m_registry = nullptr;
    EmiLoaderBindings m_bindings{};
    const engine::ProgramImage* m_entry_image = nullptr;
    const engine::ProgramImage* m_exe_image = nullptr;
    const engine::ImageFunction* m_copy_fn = nullptr;
};

void ResolveEmiDiscImages(engine::OverlayRegistry& registry, psx::DiscSource& disc);
bool InstallEmiLoader(engine::OverlayRegistry& registry, psx::DiscSource& disc,
                      const EmiLoaderBindings& bindings);
void RebindEmiHandlers();

} // namespace bof3
