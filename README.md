# bof3-decomp-port

A native PC port of Breath of Fire III (PlayStation, USA, SLUS-00422) built from the matching
decompilation, with [PsyZ](https://github.com/Xeeynamo/psyz) standing in for the PlayStation SDK and
hardware.

**Scope.** The minimum that runs the faithful game from source, start to finish: boot, overlays,
picture, input, CD reads and streams, sound and music, memory card as files. Out for now: enhanced
resolution, filters, widescreen, remapping UI, fast-forward, screenshots, mods, performance work
beyond full speed. How far it runs today: [docs/status.md](docs/status.md). Why it is built this
way: [docs/architecture.md](docs/architecture.md).

## Owner rules

- **The game stays C and as original as possible.** The decompiled sources compile unmodified,
  straight from the decomp checkout. C++20 lives only around the game, behind `extern "C"`.
- **Portability is solved around the game.** A change in the game is the last resort: the smallest
  macro-level change in the decomp, bytes unchanged, proposed to the decomp lanes, never made here.
- **Nothing blocks a later C++ move.** The port adds no C that C++ rejects.
- **MVP first.** The faithful game, nothing removed. Quality of life lives in the port layer and is
  off by default wherever it changes look or timing.

## Run it

No install step and no configuration: point `bof3` at your own copy of the game.

```sh
bof3 "Breath of Fire III (USA).cue"   # the disc image (or drop the .cue on bof3)
bof3 --disc /path/to/extracted        # a folder with SYSTEM.CNF, SLUS_004.22 and BIN/
bof3                                  # looks beside bof3, then in the current folder
```

The disc is searched in that order, then at `[disc] path` in `bof3.toml` (beside `bof3` when it is
there or with a `portable.txt` marker, otherwise in the user's config folder; `--config PATH` names
another file). On an interactive first launch with no disc found, `bof3` opens a folder picker and
remembers the checked folder in `bof3.toml`. On start the port checks the size and SHA-1 of
`SYSTEM.CNF` and `SLUS_004.22`; a wrong disc or region gets one line saying so. This repository
holds no game data and never will.

### bof3.toml

One file holds every setting; each is optional and the command line wins over it:

```toml
[disc]
path = "/path/to/Breath of Fire III (USA).cue"

[video]
internal_res = 0        # 0 = auto, 1 = native PS1, 2.. = scale (--internal-res N)

[window]                # written by bof3 when the window is resized
width = 960
height = 720

[input.keys]            # SDL key names; a list binds several keys; reloaded while the game runs
cross = ["X", "Space"]
start = "Return"
```

The buttons are `up down left right cross circle square triangle l1 r1 l2 r2 l3 r3 start select`.

## Build

```sh
make setup     # PsyZ, SDL3, toml++ and minicoro at their pinned commits
make build     # build/meson/src/app/bof3 (with BOF3_DECOMP_DIR=<built decomp>); the port core alone otherwise
make check     # format check, build, lint, tests; the slice too when BOF3_DISC is set
make release   # build/release: optimised, stripped, symbols in bof3.debug (make debug: build/debug)
make doctor    # what is missing
BOF3_DISC=game.cue BOF3_TREE=extracted/ make slice   # run the game from source and check it
```

Linux needs a 32-bit toolchain (`gcc -m32` and the X11 or Wayland, Vulkan and ALSA or PipeWire
development libraries), Meson 1.3 or newer (and CMake, which builds SDL3 only; ccache is used when
installed), Ninja, Python 3.11 or newer and `uv` (for the pinned formatters).

## Operating systems

The port reproduces the PS1 memory map, so it runs as a 32-bit x86 process with memory at
0x80000000.

- **Linux i686**: works today (an x86_64 machine with multilib).
- **Windows x86**: a 32-bit process, linked large-address-aware so 0x80000000 is user space.
  `src/os/memory_windows.cpp` maps it with `VirtualAlloc` and makes installed code executable with
  `VirtualProtect`; the development diagnostics hook traps through a vectored exception handler. CI
  cross-builds the whole game with MinGW-w64 i686 and runs the RAM mapping test under wine.
- **macOS**: no 32-bit processes since 10.15, so this form cannot run there. Another route (wasm, or
  ILP32 work in the decomp) is in the architecture's "Later".

## Architecture

The game is the decomp's C, compiled as is. It calls PsyQ by name; each name resolves to PsyZ or to
the port's `sdk` layer, nothing in between. Around it, layers with one-way dependencies, each a
Meson dependency that sees only the headers of what it links (`docs/architecture.md` has the
diagram):

- `src/os`: PS1 memory at fixed addresses and page protection, one small file per OS. Nothing else
  is OS-specific.
- `src/core`: the address space model, the PS-X EXE loader, program images and their entry thunks
  (`overlay_registry`, `call_hooks`) and the options. No SDL, PsyZ or OS headers; unit-tested.
- `src/disc`: the disc sources (CUE/BIN image, extracted folder in any case) and the identity check.
  Unit-tested.
- `src/sdk`: the SDK entry points PsyZ does not serve as the game needs them: `cd`, `gpu` (PsyQ 3.7
  packet and ordering-table layouts), `kernel` (threads as minicoro coroutines), `missing` (counted
  stubs), the PsyQ 3.7 header kit and the PsyZ rename list.
- `src/game`: the header forced into every game unit and the generated image tables' interface.
  Per-unit shims live in `src/game/unit_fixes.toml`.
- `src/dev`: diagnostics behind the fault and trap hook: an unserved call named with its caller, a
  call into a window loaded since the last refresh, reads through low pointers.
- `src/app`: start-up (settings folder, disc search, the address space), then the game's own
  `SYS_Main`.

Generated tables (program images and functions, the disc layout, per-unit shim headers) are written
under `build/*/gen` from the decomp at build time, never committed.

## What the port reads from the decomp

The contract: `build/meson/compile_commands.json` (the units and their include folders),
`build/meson/*.elf` (each image's symbols, sizes and retail bytes for the hashes), `src/` and
`include/` (compiled as is, with `include/psyq` and `include/psx/mem.h`),
`config/sdk/library-units.jsonl` (which code is SDK), `config/symbols/*.toml` (SDK provenance) and
`config/disc.toml` (the disc layout and identity hashes). Names are generated from these, never
written into the port.

## Licence

Not chosen yet; the owner decides. PsyZ's terms apply to what it contributes: MPL-2.0 for the
library sources (`psyz/src/psyz`, `psyz/src/platform`), MIT for its PsyQ decompilation and tools,
and no licence for `psyz/include`. toml++ is MIT; minicoro is public domain (Unlicense) or MIT-0.
