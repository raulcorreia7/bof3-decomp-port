# Clean-Room PsyQ Compatibility Headers

`src/psx/psyq/` provides an MIT-licensed, clean-room PlayStation 1 / PsyQ header set written from
scratch on standard C11/C++20 fixed-width types (`<stdint.h>`, `<stddef.h>`, `<stdarg.h>`,
`<string.h>`). It replaces both the decomp's staged Sony PsyQ 3.7 headers and
`third_party/psyz/include/` for `game/` builds (`-isystem src/psx/psyq` with `-DTARGET_PSX=0`).

## `-isystem` Layering

When `src/psx/psyq/` is placed on `-isystem` instead of `decomp/include/psyq/`:

1. **Standard C headers forward to the host toolchain.** `stddef.h`, `stdarg.h`, `stdlib.h`,
   `stdio.h`, and `string.h` forward via `#include_next` (or UCRT paths on MSVC) directly to the
   compiler and host C library. `stddef.h` and `stdarg.h` intentionally omit top-level include
   guards so glibc's repeated `__need_*` includes work unchanged.
1. **No `wchar_t` or `size_t` shadowing.** PsyQ 3.7's `stddef.h` redefined `size_t` and `wchar_t`,
   colliding with host toolchains and C++ built-in `wchar_t`, and omitted `offsetof`. Forwarding to
   the host `<stddef.h>` avoids those collisions across GCC, Clang, Apple Clang, MinGW, and MSVC.
1. **Fallback ordering.** If `decomp/include/psyq/` is ever kept as a fallback, pass it via
   `-idirafter` rather than `-isystem` so `#include_next` resolves to the host compiler headers
   first.

## Fixed-Width PS1 ABI Guarantees

Fixed-width types in `src/psx/psyq/*.h` are enforced by `tools/ast-grep/rules/psyq-no-bare-long.yml`
and compile-time size assertions inside the headers (`tests/compat/` verifies `sizeof` and
`offsetof` on 32-bit and 64-bit targets):

- `sys/types.h` defines `u_char` (1 byte), `u_short` (2 bytes), `u_int` (4 bytes), and `u_long` (4
  bytes) from `<stdint.h>` so retail records such as `GfxFrame` (`u_long ot[8]`, 0x90 bytes) keep
  their exact PS1 size on ILP32, LP64, and LLP64.
- `P_TAG` uses a 32-bit `uint32_t addr : 24; uint32_t len : 8;` header followed by `r0/g0/b0/code`
  (always 8 bytes), matching the PS1 GPU DMA linked-list layout rather than a host pointer.
- Records whose PS1 API explicitly exposes C pointers (`TIM_IMAGE`, `TMESH`, `QMESH`, `_SsFCALL`,
  `ENCSPUENV`, `struct DIRENTRY`, `struct EvCB`, `struct ToT`, `struct TCBH`) keep typed C pointers;
  their pointer-dependent size is verified separately.
- `inline_c.h` routes the GTE inline macros (`gte_ldv0`, `gte_ldv3c`, `gte_rtps`, `gte_rtpt`,
  `gte_stsxy*`, `gte_stszotz`, and related ops) through `Psyz_GteDataWrite`, `Psyz_GteDataRead`, and
  `Psyz_GteCommand` with no MIPS inline assembly.
