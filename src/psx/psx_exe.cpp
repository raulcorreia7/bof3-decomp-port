#include "psx/psx_exe.h"

#include "psx/address_space.h"

#include "core/endian.h"
#include "core/log.h"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string_view>

namespace psx
{
namespace
{
constexpr std::string_view kMagic = "PS-X EXE";
constexpr std::size_t kHeaderSize = 0x800;

constexpr std::size_t kPc0 = 0x10;
constexpr std::size_t kGp0 = 0x14;
constexpr std::size_t kTextAddress = 0x18;
constexpr std::size_t kTextSize = 0x1C;
constexpr std::size_t kBssAddress = 0x28;
constexpr std::size_t kBssSize = 0x2C;

bool HasMagic(std::span<const std::uint8_t> file)
{
    return file.size() >= kHeaderSize &&
           std::memcmp(file.data(), kMagic.data(), kMagic.size()) == 0;
}

bool TextFits(std::span<const std::uint8_t> file, const PsxExe& exe)
{
    return file.size() >= kHeaderSize + exe.t_size && InRam(exe.t_addr) &&
           InRam(exe.t_addr + exe.t_size - 1);
}

}

bool LoadPsxExe(std::span<const std::uint8_t> file, PsxExe& out)
{
    if (!HasMagic(file))
    {
        core::Log::Error("disc",
                         "the game program is not a PS-X EXE file; check that the disc is intact");
        return false;
    }

    out = {
        .pc0 = core::ReadLe32(file.data() + kPc0),
        .gp0 = core::ReadLe32(file.data() + kGp0),
        .t_addr = core::ReadLe32(file.data() + kTextAddress),
        .t_size = core::ReadLe32(file.data() + kTextSize),
        .b_addr = core::ReadLe32(file.data() + kBssAddress),
        .b_size = core::ReadLe32(file.data() + kBssSize),
    };
    if (!TextFits(file, out))
    {
        core::Log::Error(
            "disc",
            "the game program does not fit in the console's RAM; check that the disc is intact");
        return false;
    }

    std::memcpy(HostPointer(out.t_addr), file.data() + kHeaderSize, out.t_size);
    if (out.b_size != 0 && InRam(out.b_addr))
    {
        std::memset(HostPointer(out.b_addr), 0, out.b_size);
    }
    return true;
}

}
