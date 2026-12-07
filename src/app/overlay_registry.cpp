#include "app/overlay_registry.h"

#include "base/platform.h"
#include "game/images.h"
#include "psx/address_space.h"
#include "psx/call_hooks.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <ranges>
#include <span>
#include <string_view>
#include <vector>

namespace bof3
{
namespace
{
constexpr std::uint32_t kPageSize = 0x1000U;

const void* Body(const ImageFunction& f)
{
    return f.HasBody() ? f.native : nullptr;
}

std::vector<std::uint32_t> CodePages(const ProgramImage& image)
{
    std::vector<std::uint32_t> pages;
    for (const ImageFunction& f : image.functions)
    {
        for (std::uint32_t page = f.address & ~(kPageSize - 1); page < f.address + f.size;
             page += kPageSize)
        {
            pages.push_back(page);
        }
    }

    std::ranges::sort(pages);
    const auto duplicates = std::ranges::unique(pages);
    pages.erase(duplicates.begin(), duplicates.end());
    return pages;
}

}

OverlayRegistry::OverlayRegistry(std::span<const ProgramImage> images,
                                 SetExecutableFn set_executable)
    : m_images(images.begin(), images.end()), m_set_executable(set_executable)
{
    for (const ProgramImage& image : m_images)
    {
        for (const ImageFunction& f : image.functions)
        {
            m_by_address.emplace_back(&f, &image);
        }
    }
    std::ranges::sort(m_by_address, {}, [](const auto& entry) { return entry.first->address; });
}

void OverlayRegistry::SetIdentity(std::size_t index, std::uint32_t destination,
                                  std::uint32_t first_word)
{
    if (index < m_images.size())
    {
        m_images[index].destination = destination;
        m_images[index].first_word = first_word;
    }
}

const ProgramImage* OverlayRegistry::Find(std::uint32_t destination, std::uint32_t first_word) const
{
    if (first_word == 0)
    {
        return nullptr;
    }
    return FindImage(
        [&](const ProgramImage& image)
        {
            return image.HasCodeRange() && image.destination == destination &&
                   image.first_word == first_word;
        });
}

const ProgramImage* OverlayRegistry::FindProgram(std::uint32_t first_word,
                                                 std::uint32_t entry) const
{
    return FindImage(
        [&](const ProgramImage& image)
        {
            return image.first_word == first_word &&
                   std::ranges::any_of(image.functions,
                                       [&](const ImageFunction& f) { return f.address == entry; });
        });
}

const ProgramImage* OverlayRegistry::Named(const char* name) const
{
    return FindImage([&](const ProgramImage& image)
                     { return std::string_view(image.name) == name; });
}

void OverlayRegistry::Activate(const ProgramImage& image)
{
    if (IsInstalled(image))
    {
        return;
    }
#if BOF3_PTR32
    if (image.HasCodeRange())
    {
        std::memset(HostPointer(image.code_begin), kTrapOpcode, image.code_end - image.code_begin);
    }
#endif
    for (const ImageFunction& f : image.functions)
    {
        WriteHook(f.address, f.size, Body(f));
    }
    m_installed.push_back(&image);
    CountExecutablePages(image, +1);
}

void OverlayRegistry::ForgetOverlapping(std::uint32_t begin, std::uint32_t end)
{
    for (const ProgramImage* image : std::vector(m_installed))
    {
        if (image->HasCodeRange() && begin < image->code_end && image->code_begin < end)
        {
            Forget(*image);
        }
    }
}

const ImageFunction* OverlayRegistry::FunctionAt(std::uint32_t address) const
{
    const auto [first, last] = std::ranges::equal_range(
        m_by_address, address, {}, [](const auto& entry) { return entry.first->address; });
    for (const auto& [function, image] : std::ranges::subrange(first, last))
    {
        if (IsInstalled(*image))
        {
            return function;
        }
    }
    return first == last ? nullptr : first->first;
}

const ImageFunction* OverlayRegistry::InstalledFunctionCovering(std::uint32_t address,
                                                                const ProgramImage** image) const
{
    for (const ProgramImage* candidate : m_installed)
    {
        for (const ImageFunction& f : candidate->functions)
        {
            if (address - f.address < f.size)
            {
                if (image != nullptr)
                {
                    *image = candidate;
                }
                return &f;
            }
        }
    }
    return nullptr;
}

bool OverlayRegistry::IsInstalled(const ProgramImage& image) const
{
    return std::ranges::find(m_installed, &image) != m_installed.end();
}

std::vector<const ImageFunction*> OverlayRegistry::MissingBodies() const
{
    std::vector<const ImageFunction*> missing;
    for (const auto& [function, image] : m_by_address)
    {
        if (!function->HasBody())
        {
            missing.push_back(function);
        }
    }
    return missing;
}

void OverlayRegistry::Forget(const ProgramImage& image)
{
    if (image.HasCodeRange())
    {
        ClearNativeRange(image.code_begin, image.code_end);
#if BOF3_PTR32
        std::memset(HostPointer(image.code_begin), kTrapOpcode, image.code_end - image.code_begin);
#endif
    }
    std::erase(m_installed, &image);
    CountExecutablePages(image, -1);
}

void OverlayRegistry::CountExecutablePages(const ProgramImage& image, int delta)
{
    if (m_set_executable == nullptr)
    {
        return;
    }
    for (const std::uint32_t page : CodePages(image))
    {
        int& users = m_executable_pages[page];
        const bool was_executable = users > 0;
        users += delta;
        if (was_executable != (users > 0))
        {
            m_set_executable(page, kPageSize, users > 0);
        }
    }
}

}
