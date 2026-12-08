#pragma once

#include "game/images.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <unordered_map>
#include <utility>
#include <vector>

namespace bof3
{
class OverlayRegistry
{
public:
    using SetExecutableFn = bool (*)(std::uint32_t address, std::uint32_t size, bool executable);

    OverlayRegistry(std::span<const ProgramImage> images, SetExecutableFn set_executable);

    [[nodiscard]] std::span<const ProgramImage> All() const { return m_images; }

    void SetIdentity(std::size_t index, std::uint32_t destination, std::uint32_t first_word);
    [[nodiscard]] const ProgramImage* Find(std::uint32_t destination,
                                           std::uint32_t first_word) const;
    [[nodiscard]] const ProgramImage* FindProgram(std::uint32_t first_word,
                                                  std::uint32_t entry) const;
    [[nodiscard]] const ProgramImage* Named(const char* name) const;
    void Activate(const ProgramImage& image);
    void ForgetOverlapping(std::uint32_t begin, std::uint32_t end);
    [[nodiscard]] const ImageFunction* FunctionAt(std::uint32_t address) const;
    const ImageFunction* InstalledFunctionCovering(std::uint32_t address,
                                                   const ProgramImage** image) const;
    [[nodiscard]] bool IsInstalled(const ProgramImage& image) const;

    [[nodiscard]] std::span<const ProgramImage* const> Installed() const { return m_installed; }

    [[nodiscard]] std::vector<const ImageFunction*> MissingBodies() const;

private:
    template <typename Pred> [[nodiscard]] const ProgramImage* FindImage(Pred&& pred) const
    {
        for (const ProgramImage& image : m_images)
        {
            if (pred(image))
            {
                return &image;
            }
        }
        return nullptr;
    }

    void Forget(const ProgramImage& image);
    void CountExecutablePages(const ProgramImage& image, int delta);

    std::vector<ProgramImage> m_images;
    SetExecutableFn m_set_executable;
    std::vector<const ProgramImage*> m_installed;
    std::vector<std::pair<const ImageFunction*, const ProgramImage*>> m_by_address;
    std::unordered_map<std::uint32_t, int> m_executable_pages;
};

}
