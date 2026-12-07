# Clean-Room PsyQ Compatibility Headers

`src/game/compat/psyq/` provides an MIT-licensed, clean-room PlayStation 1 / PsyQ header set written
from scratch on standard C11/C++20 fixed-width types (`<stdint.h>`, `<stddef.h>`, `<stdarg.h>`,
`<string.h>`). It replaces both the decomp's staged Sony PsyQ 3.7 headers and the unlicensed
`third_party/psyz/include/` surface for `game/` builds.

## `-isystem` Layering

When `src/game/compat/psyq/` is placed on the compiler's `-isystem` search path instead of
`decomp/include/psyq/`:

1. **Standard C headers forward to the host toolchain.** `stddef.h`, `stdarg.h`, `stdlib.h`,
   `stdio.h`, and `string.h` forward via `#include_next` (or UCRT paths on MSVC) directly to the
   compiler and host C library. `stddef.h` and `stdarg.h` intentionally omit top-level include
   guards so glibc's repeated `__need_*` includes work unchanged.
1. **No `wchar_t` or `size_t` shadowing.** PsyQ 3.7's `stddef.h` redefined `size_t` as
   `unsigned int` and `wchar_t` as `unsigned long`, colliding with MinGW/MSVC (`unsigned short`),
   Linux/macOS LP64 (`unsigned long` / `int`), and C++ built-in `wchar_t`, and omitted `offsetof`.
   Forwarding to the host `<stddef.h>` eliminates those collisions permanently on GCC, Clang, Apple
   Clang, MinGW, and MSVC.
1. **Fallback ordering.** If `decomp/include/psyq/` is ever kept as a fallback during a transition,
   pass it via `-idirafter` rather than `-isystem` so `#include_next` from `src/game/compat/psyq/`
   resolves to the host compiler headers first.

## Fixed-Width PS1 ABI Guarantees

Every PlayStation 1 hardware packet, DMA tag, GTE vector/matrix, CD-ROM descriptor, SPU attribute,
VAB audio header, MDEC table, and kernel execution record uses explicit fixed-width types (`int8_t`,
`uint8_t`, `int16_t`, `uint16_t`, `int32_t`, `uint32_t`) — never bare `long` or host
`unsigned long`:

- `sys/types.h` defines `u_char` (1 byte), `u_short` (2 bytes), `u_int` (4 bytes), and `u_long` (4
  bytes) from `<stdint.h>` so retail records such as `GfxFrame` (`u_long ot[8]`, 0x90 bytes) keep
  their exact PS1 size on 32-bit ILP32, 64-bit LP64 (Linux/macOS), and 64-bit LLP64 (Windows).
- `P_TAG` uses a 32-bit `uint32_t addr : 24; uint32_t len : 8;` header followed by `r0/g0/b0/code`
  (always 8 bytes), matching the PS1 GPU DMA linked-list layout rather than a host pointer.
- Compile-time size assertions (`_Static_assert` in C11, `static_assert` in C++20, and a negative
  array size fallback in gnu89) guard every fixed-layout struct directly inside the headers, and
  `tests/compat/` verifies both `sizeof` and key `offsetof` values on 32-bit and 64-bit targets.
- Records whose PS1 API explicitly exposes C pointers (`TIM_IMAGE`, `TMESH`, `QMESH`, `_SsFCALL`,
  `ENCSPUENV`, `struct DIRENTRY`, `struct EvCB`, `struct ToT`, `struct TCBH`) keep typed C pointers
  so callers can dereference them naturally; their pointer-dependent size is verified separately.
- `inline_c.h` routes the GTE inline macros (`gte_ldv0`, `gte_ldv3c`, `gte_rtps`, `gte_rtpt`,
  `gte_stsxy*`, `gte_stszotz`, and related ops) through the portable C entry points
  `Psyz_GteDataWrite`, `Psyz_GteDataRead`, and `Psyz_GteCommand` with no MIPS inline assembly.

## Wave 2 Cutover

This header pack lands standalone with zero changes to `src/game/CMakeLists.txt` or
`src/game/bof3_port.h`. The Wave 2 cutover then only needs to:

1. Point `src/game/CMakeLists.txt` at `bof3_psyq_compat` (`-isystem src/game/compat/psyq`) instead
   of `decomp/include/psyq` (and remove the legacy `src/game/compat/inline_c.h` shim).
1. Remove the `#ifdef _WIN32 #define _WCHAR_T #endif` workaround from `src/game/bof3_port.h`.
1. Retire any remaining references to unlicensed `third_party/psyz/include/` headers as `src/sdk`
   migrates to the fixed-width surface.
