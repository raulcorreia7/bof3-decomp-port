#pragma once

#include "core/address_space.h"

#include <cstdint>

namespace bof3::sdk::gpu {
using u32 = std::uint32_t;

inline constexpr u32 kTermAddr = 0x00FFFFFFU;
inline constexpr u32 kLineTerminator = 0x55555555U;

inline u32* Words(void* p) {
    return static_cast<u32*>(p);
}

inline u32 Addr24(const void* p) {
    return bof3::GuestAddress(p) & kTermAddr;
}

inline void SetLen(void* p, u32 len) {
    Words(p)[0] = (Words(p)[0] & kTermAddr) | (len << 24);
}

inline void SetAddr(void* p, u32 addr24) {
    Words(p)[0] = (Words(p)[0] & 0xFF000000U) | (addr24 & kTermAddr);
}

inline void SetCode(void* p, std::uint8_t code) {
    static_cast<std::uint8_t*>(p)[7] = code;
}

inline std::uint8_t GetCode(void* p) {
    return static_cast<std::uint8_t*>(p)[7];
}

inline void SetPrim(void* p, u32 len, std::uint8_t code) {
    SetLen(p, len);
    SetCode(p, code);
}

inline void SetLine(void* p, u32 len, std::uint8_t code) {
    SetPrim(p, len, code);
    Words(p)[len] = kLineTerminator;
}

}
