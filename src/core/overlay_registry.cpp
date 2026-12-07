#include "core/overlay_registry.h"

#include "core/address_space.h"
#include "core/call_hooks.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <ranges>
#include <span>
#include <string_view>
#include <vector>

namespace bof3 {
namespace {
constexpr std::uint32_t kPageSize = 0x1000U;

const void* Body(const ImageFunction& f) {
    return f.HasBody() ? f.native : nullptr;
}

std::vector<std::uint32_t> CodePages(const ProgramImage& image) {
    std::vector<std::uint32_t> pages;
    for (const ImageFunction& f : image.functions) {
        for (std::uint32_t page = f.address & ~(kPageSize - 1); page < f.address + f.size;
             page += kPageSize) {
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
    : images_(images.begin(), images.end()), set_executable_(set_executable) {
    for (const ProgramImage& image : images_) {
        for (const ImageFunction& f : image.functions) {
            by_address_.emplace_back(&f, &image);
        }
    }
    std::ranges::sort(by_address_, {}, [](const auto& entry) { return entry.first->address; });
}

void OverlayRegistry::SetIdentity(std::size_t index, std::uint32_t destination,
                                  std::uint32_t first_word) {
    if (index < images_.size()) {
        images_[index].destination = destination;
        images_[index].first_word = first_word;
    }
}

const ProgramImage* OverlayRegistry::Find(std::uint32_t destination,
                                          std::uint32_t first_word) const {
    if (first_word == 0) {
        return nullptr;
    }
    const auto found = std::ranges::find_if(images_, [&](const ProgramImage& image) {
        return image.HasCodeRange() && image.destination == destination &&
               image.first_word == first_word;
    });
    return found == images_.end() ? nullptr : &*found;
}

const ProgramImage* OverlayRegistry::FindProgram(std::uint32_t first_word,
                                                 std::uint32_t entry) const {
    const auto found = std::ranges::find_if(images_, [&](const ProgramImage& image) {
        return image.first_word == first_word &&
               std::ranges::any_of(image.functions,
                                   [&](const ImageFunction& f) { return f.address == entry; });
    });
    return found == images_.end() ? nullptr : &*found;
}

const ProgramImage* OverlayRegistry::Named(const char* name) const {
    const auto found = std::ranges::find_if(
        images_, [&](const ProgramImage& image) { return std::string_view(image.name) == name; });
    return found == images_.end() ? nullptr : &*found;
}

void OverlayRegistry::Activate(const ProgramImage& image) {
    if (IsInstalled(image)) {
        return;
    }
#if UINTPTR_MAX == 0xFFFFFFFFu
    if (image.HasCodeRange()) {
        std::memset(HostPointer(image.code_begin), kTrapOpcode, image.code_end - image.code_begin);
    }
#endif
    for (const ImageFunction& f : image.functions) {
        WriteHook(f.address, f.size, Body(f));
    }
    installed_.push_back(&image);
    CountExecutablePages(image, +1);
}

void OverlayRegistry::ForgetOverlapping(std::uint32_t begin, std::uint32_t end) {
    for (const ProgramImage* image : std::vector(installed_)) {
        if (image->HasCodeRange() && begin < image->code_end && image->code_begin < end) {
            Forget(*image);
        }
    }
}

const ImageFunction* OverlayRegistry::FunctionAt(std::uint32_t address) const {
    const auto [first, last] = std::ranges::equal_range(
        by_address_, address, {}, [](const auto& entry) { return entry.first->address; });
    for (const auto& [function, image] : std::ranges::subrange(first, last)) {
        if (IsInstalled(*image)) {
            return function;
        }
    }
    return first == last ? nullptr : first->first;
}

const ImageFunction* OverlayRegistry::InstalledFunctionCovering(std::uint32_t address,
                                                                const ProgramImage** image) const {
    for (const ProgramImage* candidate : installed_) {
        for (const ImageFunction& f : candidate->functions) {
            if (address - f.address < f.size) {
                if (image) {
                    *image = candidate;
                }
                return &f;
            }
        }
    }
    return nullptr;
}

bool OverlayRegistry::IsInstalled(const ProgramImage& image) const {
    return std::ranges::find(installed_, &image) != installed_.end();
}

std::vector<const ImageFunction*> OverlayRegistry::MissingBodies() const {
    std::vector<const ImageFunction*> missing;
    for (const auto& [function, image] : by_address_) {
        if (!function->HasBody()) {
            missing.push_back(function);
        }
    }
    return missing;
}

void OverlayRegistry::Forget(const ProgramImage& image) {
    if (image.HasCodeRange()) {
        ClearNativeRange(image.code_begin, image.code_end);
#if UINTPTR_MAX == 0xFFFFFFFFu
        std::memset(HostPointer(image.code_begin), kTrapOpcode, image.code_end - image.code_begin);
#endif
    }
    std::erase(installed_, &image);
    CountExecutablePages(image, -1);
}

void OverlayRegistry::CountExecutablePages(const ProgramImage& image, int delta) {
    if (!set_executable_) {
        return;
    }
    for (std::uint32_t page : CodePages(image)) {
        int& users = executable_pages_[page];
        const bool was_executable = users > 0;
        users += delta;
        if (was_executable != (users > 0)) {
            set_executable_(page, kPageSize, users > 0);
        }
    }
}

}
