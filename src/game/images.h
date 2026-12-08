#pragma once

#include <cstdint>
#include <span>

namespace bof3
{

struct ImageFunction
{
    std::uint32_t address = 0;
    std::uint32_t size = 0;
    const char* name = nullptr;
    const void* native = nullptr;

    [[nodiscard]] bool HasBody() const
    {
        return reinterpret_cast<std::uintptr_t>(native) != address;
    }
};

struct ProgramImage
{
    const char* name = nullptr;
    const char* disc_id = nullptr;
    std::span<const ImageFunction> functions;
    std::uint32_t destination = 0;
    std::uint32_t first_word = 0;
    std::uint32_t code_begin = 0;
    std::uint32_t code_end = 0;

    [[nodiscard]] bool HasCodeRange() const { return code_end > code_begin; }
};

namespace generated
{
extern const std::span<const ProgramImage> kProgramImages;
}

}
