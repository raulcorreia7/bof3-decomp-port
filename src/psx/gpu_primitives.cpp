#include "gpu_tag.h"

#include <cstdint>

namespace
{
using bof3::GpuGetCode;
using bof3::GpuSetCode;
using bof3::GpuSetLine;
using bof3::GpuSetPrim;

struct PrimSpec
{
    std::uint32_t words;
    std::uint8_t code;
};

constexpr std::uint8_t kSemiTransparent = 0x02;
constexpr std::uint8_t kRawTexture = 0x01;

constexpr PrimSpec kPolyF3{4, 0x20};
constexpr PrimSpec kPolyFT3{7, 0x24};
constexpr PrimSpec kPolyG3{6, 0x30};
constexpr PrimSpec kPolyGT3{9, 0x34};
constexpr PrimSpec kPolyF4{5, 0x28};
constexpr PrimSpec kPolyFT4{9, 0x2C};
constexpr PrimSpec kPolyG4{8, 0x38};
constexpr PrimSpec kPolyGT4{12, 0x3C};

constexpr PrimSpec kSprt8{3, 0x74};
constexpr PrimSpec kSprt16{3, 0x7C};
constexpr PrimSpec kSprt{4, 0x64};

constexpr PrimSpec kTile1{2, 0x68};
constexpr PrimSpec kTile8{2, 0x70};
constexpr PrimSpec kTile16{2, 0x78};
constexpr PrimSpec kTile{3, 0x60};

constexpr PrimSpec kLineF2{3, 0x40};
constexpr PrimSpec kLineG2{4, 0x50};
constexpr PrimSpec kLineF3{5, 0x48};
constexpr PrimSpec kLineG3{7, 0x58};
constexpr PrimSpec kLineF4{6, 0x4C};
constexpr PrimSpec kLineG4{9, 0x5C};

std::uint8_t WithFlag(std::uint8_t code, std::uint8_t flag, int on)
{
    return static_cast<std::uint8_t>(on != 0 ? (code | flag) : (code & ~flag));
}

}

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    void SetPolyF3(void* p)
    {
        GpuSetPrim(p, kPolyF3.words, kPolyF3.code);
    }

    void SetPolyFT3(void* p)
    {
        GpuSetPrim(p, kPolyFT3.words, kPolyFT3.code);
    }

    void SetPolyG3(void* p)
    {
        GpuSetPrim(p, kPolyG3.words, kPolyG3.code);
    }

    void SetPolyGT3(void* p)
    {
        GpuSetPrim(p, kPolyGT3.words, kPolyGT3.code);
    }

    void SetPolyF4(void* p)
    {
        GpuSetPrim(p, kPolyF4.words, kPolyF4.code);
    }

    void SetPolyFT4(void* p)
    {
        GpuSetPrim(p, kPolyFT4.words, kPolyFT4.code);
    }

    void SetPolyG4(void* p)
    {
        GpuSetPrim(p, kPolyG4.words, kPolyG4.code);
    }

    void SetPolyGT4(void* p)
    {
        GpuSetPrim(p, kPolyGT4.words, kPolyGT4.code);
    }

    void SetSprt8(void* p)
    {
        GpuSetPrim(p, kSprt8.words, kSprt8.code);
    }

    void SetSprt16(void* p)
    {
        GpuSetPrim(p, kSprt16.words, kSprt16.code);
    }

    void SetSprt(void* p)
    {
        GpuSetPrim(p, kSprt.words, kSprt.code);
    }

    void SetTile1(void* p)
    {
        GpuSetPrim(p, kTile1.words, kTile1.code);
    }

    void SetTile8(void* p)
    {
        GpuSetPrim(p, kTile8.words, kTile8.code);
    }

    void SetTile16(void* p)
    {
        GpuSetPrim(p, kTile16.words, kTile16.code);
    }

    void SetTile(void* p)
    {
        GpuSetPrim(p, kTile.words, kTile.code);
    }

    void SetLineF2(void* p)
    {
        GpuSetPrim(p, kLineF2.words, kLineF2.code);
    }

    void SetLineG2(void* p)
    {
        GpuSetPrim(p, kLineG2.words, kLineG2.code);
    }

    void SetLineF3(void* p)
    {
        GpuSetLine(p, kLineF3.words, kLineF3.code);
    }

    void SetLineG3(void* p)
    {
        GpuSetLine(p, kLineG3.words, kLineG3.code);
    }

    void SetLineF4(void* p)
    {
        GpuSetLine(p, kLineF4.words, kLineF4.code);
    }

    void SetLineG4(void* p)
    {
        GpuSetLine(p, kLineG4.words, kLineG4.code);
    }

    void SetSemiTrans(void* p, int abe)
    {
        GpuSetCode(p, WithFlag(GpuGetCode(p), kSemiTransparent, abe));
    }

    void SetShadeTex(void* p, int tge)
    {
        GpuSetCode(p, WithFlag(GpuGetCode(p), kRawTexture, tge));
    }
}
// NOLINTEND(readability-identifier-naming)
