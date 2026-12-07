#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <unordered_map>
#include <utility>
#include <vector>

namespace bof3 {
struct ImageFunction {
    std::uint32_t address;
    std::uint32_t size;
    const char* name;
    const void* native;

    [[nodiscard]] bool HasBody() const {
        return reinterpret_cast<std::uintptr_t>(native) != address;
    }
};

struct ProgramImage {
    const char* name;
    const char* disc_id;
    std::span<const ImageFunction> functions;
    std::uint32_t destination;
    std::uint32_t first_word;
    std::uint32_t code_begin;
    std::uint32_t code_end;

    [[nodiscard]] bool HasCodeRange() const { return code_end > code_begin; }
};

class OverlayRegistry {
public:
    using SetExecutableFn = bool (*)(std::uint32_t address, std::uint32_t size, bool executable);

    OverlayRegistry(std::span<const ProgramImage> images, SetExecutableFn set_executable);

    [[nodiscard]] std::span<const ProgramImage> All() const { return images_; }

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

    [[nodiscard]] std::span<const ProgramImage* const> Installed() const { return installed_; }

    [[nodiscard]] std::vector<const ImageFunction*> MissingBodies() const;

private:
    void Forget(const ProgramImage& image);
    void CountExecutablePages(const ProgramImage& image, int delta);

    std::vector<ProgramImage> images_;
    SetExecutableFn set_executable_;
    std::vector<const ProgramImage*> installed_;
    std::vector<std::pair<const ImageFunction*, const ProgramImage*>> by_address_;
    std::unordered_map<std::uint32_t, int> executable_pages_;
};

}
