# Building

`bof3-decomp-port` builds as a native 64-bit executable using CMake 3.28 or newer, Ninja, a C++23
compiler (GCC, Clang, or MinGW-w64), Python 3.11 or newer, and `uv` (for pinned formatters). Run
`make doctor` to check what is installed on your host.

On Linux, install the SDL3 development headers for X11/Wayland and ALSA/PipeWire (`libx11-dev`,
`libxext-dev`, `libxrandr-dev`, `libxcursor-dev`, `libxi-dev`, `libxfixes-dev`, `libxss-dev`,
`libxtst-dev`, `libasound2-dev`).

## Quick build

From a clean clone:

```sh
make setup                        # fetch PsyZ, SDL3, toml++, minicoro, and bof3-decomp submodules
make build                        # build build/linux-x64/bof3-enhanced (playable Debug, -Og -g3)
make build PRESET=linux-x64-release  # build Release (-O2 -DNDEBUG + LTO)
make package                      # package bof3 and bof3-classic archives under build/linux-x64-release/dist/
make package FLAVOR=chocolate     # package one flavour: vanilla or chocolate
```

Run the game with your disc ([README](../README.md#quick-start)):

```sh
make run DISC="Breath of Fire III (USA).cue"
```

## CMake presets

Pass `PRESET=<name>` to `make` or invoke `cmake --preset <name>` directly. Run `make presets` (or
inspect `CMakePresets.json`) for the full list of OS/arch and sanitizer presets.

`linux-x64-native` is the Release build with `-march=native` on the port's own code, for playing on
the machine that built it. Never use it for a release or a package: the binary may not start on
another CPU.

Pass `-DBOF3_GAME=ON` when calling `cmake --preset` directly to include all game translation units
from `third_party/bof3-decomp` (the `Makefile` passes `BOF3_DECOMP_DIR` automatically).

## Checks and tests

| Command                                              | What it runs                                                          |
| ---------------------------------------------------- | --------------------------------------------------------------------- |
| `make test`                                          | Unit tests that need no game data                                     |
| `make format CHECK=1`                                | Verify `clang-format`, `ruff`, and `mdformat` formatting              |
| `make lint`                                          | `clang-tidy`, `ruff`, `ripwire --arch=arch_rules.txt`, and `ast-grep` |
| `make check`                                         | Format check, build, lint, tests, and `slice` when `BOF3_DISC` is set |
| `BOF3_DISC=game.cue BOF3_TREE=extracted/ make slice` | Boot to the title screen on your disc and compare                     |

`make help` lists the remaining targets (`run`, `soak`, `doctor`, `clean`).
