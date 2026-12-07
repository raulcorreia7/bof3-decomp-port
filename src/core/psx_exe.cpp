#include "core/psx_exe.h"

#include "core/address_space.h"
#include "core/log.h"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <span>
#include <string_view>

namespace bof3 {
namespace {
constexpr std::string_view kMagic = "PS-X EXE";
constexpr std::size_t kHeaderSize = 0x800;

constexpr std::size_t kPc0 = 0x10;
constexpr std::size_t kGp0 = 0x14;
constexpr std::size_t kTextAddress = 0x18;
constexpr std::size_t kTextSize = 0x1C;
constexpr std::size_t kBssAddress = 0x28;
constexpr std::size_t kBssSize = 0x2C;

std::uint32_t ReadLe32(std::span<const std::uint8_t> file, std::size_t offset) {
    std::uint32_t value = 0;
    for (std::size_t i = 0; i < sizeof(value); ++i) {
        value |= static_cast<std::uint32_t>(file[offset + i]) << (8 * i);
    }
    return value;
}

bool HasMagic(std::span<const std::uint8_t> file) {
    return file.size() >= kHeaderSize &&
           std::memcmp(file.data(), kMagic.data(), kMagic.size()) == 0;
}

bool TextFits(std::span<const std::uint8_t> file, const PsxExe& exe) {
    return file.size() >= kHeaderSize + exe.t_size && InRam(exe.t_addr) &&
           InRam(exe.t_addr + exe.t_size - 1);
}

}

bool LoadPsxExe(std::span<const std::uint8_t> file, PsxExe& out) {
    if (!HasMagic(file)) {
        Log::Error("disc",
                   "the game program is not a PS-X EXE file; check that the disc is intact");
        return false;
    }

    out = {
        .pc0 = ReadLe32(file, kPc0),
        .gp0 = ReadLe32(file, kGp0),
        .t_addr = ReadLe32(file, kTextAddress),
        .t_size = ReadLe32(file, kTextSize),
        .b_addr = ReadLe32(file, kBssAddress),
        .b_size = ReadLe32(file, kBssSize),
    };
    if (!TextFits(file, out)) {
        Log::Error(
            "disc",
            "the game program does not fit in the console's RAM; check that the disc is intact");
        return false;
    }

    std::memcpy(HostPointer(out.t_addr), file.data() + kHeaderSize, out.t_size);
    if (out.b_size != 0 && InRam(out.b_addr)) {
        std::memset(HostPointer(out.b_addr), 0, out.b_size);
    }
    return true;
}

}
