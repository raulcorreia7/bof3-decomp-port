# Architecture

Out of the box, `bof3-decomp-port` runs *Breath of Fire III* with original console logic, timing,
visuals, and sound on modern 64-bit hardware. Optional comfort features sit outside the game loop
and stay off by default unless enabled.

## Layer boundaries

The codebase is split into four flat libraries under `src/` (`core`, `psx`, `engine`, `game`) plus
clean-room PsyQ C ABI headers under `src/psx/psyq/`. Each library declares a CMake
`FILE_SET HEADERS` interface, and `arch_rules.txt` is the source of truth for allowed downward
dependencies (enforced by `make lint` via `ripwire . --arch=arch_rules.txt`; see the overview
diagram in [README.md](../README.md#four-layer-architecture)).

## Key design choices

- **Native 64-bit execution with zero code-blob loading.** All 428 program images from
  `third_party/bof3-decomp` compile directly with `-DTARGET_PSX=0` into native 64-bit code for Linux
  (`x86_64`), Windows (`x64`), and macOS (`arm64` / `x86_64`). No runtime code patching,
  fixed-address 32-bit `mmap`, or x86 thunking is needed.
- **Portable memory arenas and native 64-bit ordering tables.** `src/psx/arena.cpp` provides
  portable PS1 RAM and scratchpad arenas, while `OT_TYPE` / `O_TAG` store native host pointers
  directly in GPU ordering tables with zero 24-bit pointer compression.
- **Own SDL3 GPU renderer and C++20 SPU.** `src/psx/gpu_sdl3_*.cpp` implements VRAM, primitive
  drawing, internal resolution scaling, 3D texture filtering, and post-processing display shaders
  (`Off`, `Scanlines`, `CRT`, `LCD`) on SDL3 GPU. `src/psx/spu.cpp` and `src/psx/cd_xa.cpp` run a
  hardware-exact C++20 SPU with zero-rotate XA-ADPCM decoding and Hermite resampling.
- **Disc abstraction.** `psx::IDiscSource` provides the disc seam and supports both `.cue`/`.bin`
  images (`cue_image.cpp`, `psx::CCueImage`) and extracted disc folders (`extracted_tree.cpp`,
  `psx::CExtractedTree`).
- **Deterministic `engine::Machine`.** `Machine::RunFrame(Pads)` advances the game's `minicoro`
  coroutine by exactly one VBlank. `Snapshot()` and `Restore()` serialize PS1 RAM, scratchpad, GPU,
  SPU, CD, and coroutine state for save states (`slot_1.b3s` to `slot_10.b3s`) and rewind (`F4`).
- **Three-thread runtime budget.**
  1. Main thread: window events, SDL3 GPU presentation, native UI overlay, input routing, and the
     `FrameClock`-paced game coroutine.
  1. Audio callback thread: SDL3 pull callback reading from the lock-free SPU/XA ring buffer with
     Hermite resampling and configurable latency target (`25 ms`, `35 ms`, or `50 ms`).
  1. Disk worker thread (`engine::DiskWorker`): asynchronous saves for `.b3s` states, PNG
     screenshots, and `.mcr` memory cards so file writes never stall frame pacing.

## Generated build inputs

Generated files live under `build/<preset>/gen` and are never committed:

| Input                                                      | Kind                | Output                                                               |
| ---------------------------------------------------------- | ------------------- | -------------------------------------------------------------------- |
| `third_party/bof3-decomp` (`native_game` + `native_slots`) | Decomp CMake target | Native game units, slot dispatch runtime, and mutable state metadata |
| `third_party/bof3-decomp/config/disc.toml`                 | Build-time input    | `disc_layout.cpp` (LBA map and `SLUS-00422` verification table)      |
| `src/psx/psyz_renames.h`                                   | Declarative         | Symbol renames at the PsyZ boundary                                  |

## Settings, saves, and logs

- **`bof3.toml`:** One TOML file holds `[disc]`, `[video]`, `[audio]`, `[gameplay]`, `[cheats]`,
  `[window]`, `[log]`, `[input]`, `[input.keys]`, and `[input.pad]`. Controls hot-reload while the
  game runs.
- **Memory cards and Save CLI:** `card1.mcr` and `card2.mcr` are raw PlayStation memory card images.
  `bof3 save export` and `bof3 save import` convert individual Breath of Fire III save slots to and
  from TOML or JSON and update the slot checksum on import.
- **Logs:** `bof3.log` (and `bof3.previous.log`) live in the user config folder, or next to `bof3`
  in portable mode (`portable.txt`). Headless runs write no log file unless `--log-file` is passed.

## SDK headers

Game translation units compile against `src/psx/psyq/` (`bof3_psyq_compat`, MIT-licensed clean-room
fixed-width headers on `-isystem`) and `bof3-decomp`'s `include/types.h`.
