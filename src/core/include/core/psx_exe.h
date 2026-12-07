#pragma once

#include <cstdint>
#include <span>

namespace bof3 {
struct PsxExe {
    std::uint32_t pc0;
    std::uint32_t gp0;
    std::uint32_t t_addr;
    std::uint32_t t_size;
    std::uint32_t b_addr;
    std::uint32_t b_size;
};

bool LoadPsxExe(std::span<const std::uint8_t> file, PsxExe& out);

}
