#include "gpu_tag.h"

#include <cstdint>

namespace {
using bof3::sdk::gpu::GetCode;
using bof3::sdk::gpu::SetCode;
using bof3::sdk::gpu::SetLine;
using bof3::sdk::gpu::SetPrim;

constexpr std::uint8_t kSemiTransparent = 0x02;
constexpr std::uint8_t kRawTexture = 0x01;

std::uint8_t WithFlag(std::uint8_t code, std::uint8_t flag, int on) {
    return static_cast<std::uint8_t>(on ? (code | flag) : (code & ~flag));
}

}

extern "C" {
void SetPolyF3(void* p) {
    SetPrim(p, 4, 0x20);
}

void SetPolyFT3(void* p) {
    SetPrim(p, 7, 0x24);
}

void SetPolyG3(void* p) {
    SetPrim(p, 6, 0x30);
}

void SetPolyGT3(void* p) {
    SetPrim(p, 9, 0x34);
}

void SetPolyF4(void* p) {
    SetPrim(p, 5, 0x28);
}

void SetPolyFT4(void* p) {
    SetPrim(p, 9, 0x2C);
}

void SetPolyG4(void* p) {
    SetPrim(p, 8, 0x38);
}

void SetPolyGT4(void* p) {
    SetPrim(p, 12, 0x3C);
}

void SetSprt8(void* p) {
    SetPrim(p, 3, 0x74);
}

void SetSprt16(void* p) {
    SetPrim(p, 3, 0x7C);
}

void SetSprt(void* p) {
    SetPrim(p, 4, 0x64);
}

void SetTile1(void* p) {
    SetPrim(p, 2, 0x68);
}

void SetTile8(void* p) {
    SetPrim(p, 2, 0x70);
}

void SetTile16(void* p) {
    SetPrim(p, 2, 0x78);
}

void SetTile(void* p) {
    SetPrim(p, 3, 0x60);
}

void SetLineF2(void* p) {
    SetPrim(p, 3, 0x40);
}

void SetLineG2(void* p) {
    SetPrim(p, 4, 0x50);
}

void SetLineF3(void* p) {
    SetLine(p, 5, 0x48);
}

void SetLineG3(void* p) {
    SetLine(p, 7, 0x58);
}

void SetLineF4(void* p) {
    SetLine(p, 6, 0x4C);
}

void SetLineG4(void* p) {
    SetLine(p, 9, 0x5C);
}

void SetSemiTrans(void* p, int abe) {
    SetCode(p, WithFlag(GetCode(p), kSemiTransparent, abe));
}

void SetShadeTex(void* p, int tge) {
    SetCode(p, WithFlag(GetCode(p), kRawTexture, tge));
}
}
