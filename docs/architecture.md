# Architecture

Out of the box, `bof3-decomp-port` runs *Breath of Fire III* with original console logic, timing,
visuals, and sound on modern 64-bit hardware. Optional comfort features sit outside the game loop
and stay off by default unless enabled.

## Four-layer layout

The codebase is organized into four flat libraries under `src/`, plus clean-room PsyQ C ABI headers
under `src/psx/psyq/`. Each library declares an explicit CMake `FILE_SET HEADERS` interface, and
`arch_rules.txt` enforces strict downward dependencies via `ripwire . --arch=arch_rules.txt`.

```mermaid
flowchart TD
    game["game (bof3 C units, EMI loader, entry)"]
    engine["engine (Machine, FrameClock, overlay, save CLI, mods)"]
    psx["psx (PS1 RAM/arenas, SDL3 GPU, SPU/XA, CD, OverrideDisc)"]
    psyq["psx/psyq (clean-room C ABI headers)"]
    core["core (logging, fs, endian, crc32, platform)"]

    game --> engine
    game --> psx
    game --> psyq
    game --> core
    engine --> psx
    engine --> psyq
    engine --> core
    psx --> psyq
    psx --> core
```

| Layer    | May use                                                  | May not use                                       | Tested by   |
| -------- | -------------------------------------------------------- | ------------------------------------------------- | ----------- |
| `core`   | C++20 stdlib, thin OS helpers                            | `psyq`, `psx`, `engine`, `game`, `third_party`    | `make test` |
| `psyq`   | Pure C ABI headers (`src/psx/psyq/`)                     | Any other layer or `third_party`                  | `make test` |
| `psx`    | `core`, `psyq`, `third_party` (SDL3, PsyZ, minicoro)     | `engine`, `game`                                  | `make test` |
| `engine` | `core`, `psyq`, public `psx` headers                     | `game`, private `psx` headers, `third_party/psyz` | `make test` |
| `game`   | `core`, `psyq`, public `psx` headers, `engine`, decomp C | `third_party`, private `psx` headers              | `make test` |

## Key design choices

- **Native 64-bit execution with zero code-blob loading.** All 428 program images from
  `third_party/bof3-decomp` compile directly with `-DTARGET_PSX=0` into native 64-bit code for Linux
  (`x86_64`), Windows (`x64`), and macOS (`arm64` / `x86_64`). No runtime code patching,
  fixed-address 32-bit `mmap`, or x86 thunking is needed.
- **Portable memory arenas.** `src/psx/arena.cpp` and `src/psx/gfx_arena.cpp` provide portable PS1
  RAM, scratchpad, and a 4-byte GPU ordering-table tag arena so retail data layouts and GPU packet
  chains work identically on 64-bit pointers.
- **Own SDL3 GPU renderer and C++20 SPU.** `src/psx/gpu_sdl3_*.cpp` implements VRAM, primitive
  drawing, internal resolution scaling, 3D texture filtering, and post-processing display shaders
  (`Off`, `Scanlines`, `CRT`, `LCD`) on SDL3 GPU. `src/psx/spu.cpp` and `src/psx/cd_xa.cpp` run a
  hardware-exact C++20 SPU with zero-rotate XA-ADPCM decoding and Hermite resampling.
- **Disc abstraction and `OverrideDisc`.** `psx::DiscSource` supports both `.cue`/`.bin` images
  (`cue_image.cpp`) and extracted disc folders (`extracted_tree.cpp`). `psx::OverrideDisc`
  (`override_disc.cpp`) wraps any base disc source with loose replacement files from a `mods/`
  directory without repacking the retail image.
- **Deterministic `engine::Machine`.** `Machine::RunFrame(Pads)` advances the game's `minicoro`
  coroutine by exactly one VBlank. `Snapshot()` and `Restore()` serialize PS1 RAM, scratchpad, GPU,
  SPU, CD, and coroutine state for save states (`slot_1.b3s` to `slot_10.b3s`) and rewind (`F4`).
- **Three-thread runtime budget.**
  1. Main thread: window events, SDL3 GPU presentation, ImGui overlay, input routing, and the
     `FrameClock`-paced game coroutine.
  1. Audio callback thread: SDL3 pull callback reading from the lock-free SPU/XA ring buffer with
     Hermite resampling and configurable latency target (`25 ms`, `35 ms`, or `50 ms`).
  1. Disk worker thread (`engine::DiskWorker`): asynchronous saves for `.b3s` states, PNG
     screenshots, and `.mcr` memory cards so file writes never stall frame pacing.

## Generated build inputs

Generated files live under `build/<preset>/gen` and are never committed:

| Input                                                         | Kind              | Output                                                                 |
| ------------------------------------------------------------- | ----------------- | ---------------------------------------------------------------------- |
| `third_party/bof3-decomp` C units + `tools/gen/native_gen.py` | Build-time script | Native 64-bit symbol registration, overlay tables, and CMake unit list |
| `third_party/bof3-decomp/config/disc.toml`                    | Build-time input  | `disc_layout.cpp` (LBA map and `SLUS-00422` verification table)        |
| `src/psx/psyz_renames.h`                                      | Declarative       | Symbol renames at the PsyZ boundary                                    |

## Settings, saves, and logs

- **`bof3.toml`:** One TOML file holds `[disc]`, `[video]`, `[audio]`, `[gameplay]`, `[window]`,
  `[log]`, `[input]`, `[input.keys]`, and `[input.pad]`. Controls hot-reload while the game runs.
- **Memory cards and Save CLI:** `card1.mcr` and `card2.mcr` are raw PlayStation memory card images.
  `bof3 save export` and `bof3 save import` convert individual Breath of Fire III save slots to and
  from TOML or JSON and update the slot checksum on import.
- **Logs:** `bof3.log` (and `bof3.previous.log`) live in the user config folder, or next to `bof3`
  in portable mode (`portable.txt`). Headless runs write no log file unless `--log-file` is passed.

## Code style and gates

`make format` formats C++, Python, and Markdown; `make format CHECK=1` and `make lint` verify:

- `clang-format` (`.clang-format`): Allman braces, 4-space indent, 100 columns.
- `clang-tidy` (`.clang-tidy`): zero warnings on `bugprone`, `performance`, `modernize`,
  `readability`, and `include-cleaner`.
- Static checks: `cppcheck`, `ripwire . --arch=arch_rules.txt`, and `ast-grep` rules in
  `tools/ast-grep/`.
- Compiler warnings are errors (`-Wall -Wextra -Wpedantic -Wshadow -Wconversion`), with exceptions
  and RTTI disabled.
- `ruff` formats and lints `tools/`; `mdformat --wrap 100` formats Markdown.

## SDK headers

Game translation units compile against `src/psx/psyq/` (`bof3_psyq_compat`, MIT-licensed clean-room
fixed-width headers on `-isystem`) and `bof3-decomp`'s `include/types.h`. See
[docs/compat-headers.md](compat-headers.md).
