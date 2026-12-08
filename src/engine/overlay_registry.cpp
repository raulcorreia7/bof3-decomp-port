#include "engine/overlay_registry.h"

#include "psx/address_space.h"
#include "psx/call_hooks.h"

#include "core/endian.h"
#include "core/platform.h"
#include "engine/images.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <ranges>
#include <span>
#include <string_view>
#include <vector>

namespace engine
{
namespace
{
constexpr std::uint32_t kPageSize = 0x1000U;
constexpr std::size_t kImagesHeaderBytes = 8U;
constexpr std::size_t kImagesRecordBytes = 8U;
constexpr std::size_t kImagesExecOffset = 4U;

void AppendLe32(std::vector<std::uint8_t>& out, std::uint32_t value)
{
    std::array<std::uint8_t, sizeof(value)> bytes{};
    core::WriteInt<std::uint32_t, false>(bytes.data(), value);
    out.insert(out.end(), bytes.begin(), bytes.end());
}

void SaveImageRetailCode(const ProgramImage& image)
{
    for (const ImageFunction& fn : image.functions)
    {
        if (psx::InRam(fn.address) && fn.size <= psx::kRamBase + psx::kRamSize - fn.address)
        {
            psx::SaveRetailCode(fn.address, psx::HostPointer(fn.address), fn.size);
        }
    }
}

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

std::optional<std::uint32_t> OverlayRegistry::ImageIndex(const ProgramImage& image) const
{
    if (m_images.empty())
    {
        return std::nullopt;
    }
    const ProgramImage* base = m_images.data();
    const ProgramImage* target = &image;
    if (target < base || target >= base + m_images.size())
    {
        return std::nullopt;
    }
    return static_cast<std::uint32_t>(target - base);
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
#if CORE_PTR32
    if (image.HasCodeRange())
    {
        std::memset(psx::HostPointer(image.code_begin), psx::kTrapOpcode,
                    image.code_end - image.code_begin);
    }
#endif
    for (const ImageFunction& f : image.functions)
    {
        psx::WriteHook(f.address, f.size, Body(f));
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

void OverlayRegistry::ForgetAll()
{
    for (const ProgramImage* image : std::vector(m_installed))
    {
        Forget(*image);
    }
}

std::vector<std::uint8_t> OverlayRegistry::SerializeImagesChunk() const
{
    std::vector<std::uint8_t> out;
    out.reserve(kImagesHeaderBytes + (m_installed.size() * kImagesRecordBytes));
    AppendLe32(out, static_cast<std::uint32_t>(m_installed.size()));
    AppendLe32(out, m_active_exec_image.value_or(kNoExecImage));
    for (const ProgramImage* image : m_installed)
    {
        const auto index = ImageIndex(*image);
        AppendLe32(out, index.value_or(kNoExecImage));
        AppendLe32(out, image->first_word);
    }
    return out;
}

bool OverlayRegistry::ValidateImagesChunk(std::span<const std::uint8_t> data,
                                          std::vector<InstalledImageRecord>& out_records) const
{
    out_records.clear();
    if (data.size() < kImagesHeaderBytes)
    {
        return false;
    }
    const std::uint32_t count = core::ReadLe32(data.data());
    const std::uint32_t exec_index = core::ReadLe32(data.data() + kImagesExecOffset);
    if (exec_index != kNoExecImage || count > m_images.size())
    {
        return false;
    }
    if (data.size() != kImagesHeaderBytes + (static_cast<std::size_t>(count) * kImagesRecordBytes))
    {
        return false;
    }

    std::vector<bool> seen(m_images.size(), false);
    out_records.reserve(count);
    for (std::uint32_t i = 0; i < count; ++i)
    {
        const std::size_t offset =
            kImagesHeaderBytes + (static_cast<std::size_t>(i) * kImagesRecordBytes);
        const std::uint32_t index = core::ReadLe32(data.data() + offset);
        const std::uint32_t first_word = core::ReadLe32(data.data() + offset + kImagesExecOffset);
        if (index >= m_images.size() || seen[index])
        {
            out_records.clear();
            return false;
        }
        const std::uint32_t expected_word = m_images[index].first_word;
        if (expected_word != 0U && first_word != 0U && expected_word != first_word)
        {
            out_records.clear();
            return false;
        }
        seen[index] = true;
        out_records.push_back(InstalledImageRecord{.index = index, .first_word = first_word});
    }
    return true;
}

void OverlayRegistry::RestoreInstalledImages(std::span<const InstalledImageRecord> records,
                                             bool save_retail_code)
{
    ForgetAll();
    for (const InstalledImageRecord& record : records)
    {
        if (record.index >= m_images.size())
        {
            continue;
        }
        const ProgramImage& image = m_images[record.index];
        if (save_retail_code)
        {
            SaveImageRetailCode(image);
        }
        Activate(image);
    }
    if (m_after_restore != nullptr)
    {
        m_after_restore();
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
        psx::ClearNativeRange(image.code_begin, image.code_end);
#if CORE_PTR32
        std::memset(psx::HostPointer(image.code_begin), psx::kTrapOpcode,
                    image.code_end - image.code_begin);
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
