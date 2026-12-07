// Native entry points at PS1 code addresses. Retail data holds MIPS function addresses
// (handler tables, overlay headers, callbacks); the game's native code calls through them.
// Each function's PS1 entry gets a 5-byte `jmp rel32` to its native body, and the rest of
// its retail bytes a trap opcode, so a call through a retail pointer lands in native code
// and a jump into the middle of a function stops with its name. The shortest PS1 function
// (`jr ra; nop`) is 8 bytes, so a thunk always fits.
#pragma once

#include <cstdint>

namespace bof3 {

inline constexpr std::uint32_t kThunkSize = 5;
inline constexpr std::uint8_t kTrapOpcode = 0xCC;  // int3

// Turns the `size` retail bytes at `address` into a thunk to `native` followed by traps; with
// no native body, all traps.
void WriteHook(std::uint32_t address, std::uint32_t size, const void* native);

void SaveRetailCode(std::uint32_t address, const std::uint8_t* bytes, std::uint32_t size);

// Copies the retail bytes the hook at [address, address + size) replaced into `out`.
void CopyRetailCode(std::uint32_t address, std::uint32_t size, std::uint8_t* out);

}  // namespace bof3
