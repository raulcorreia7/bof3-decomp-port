# Building

`bof3-decomp-port` builds as a native 64-bit executable using CMake 3.28 or newer, Ninja, a C++20
compiler (GCC, Clang, or MinGW-w64), Python 3.11 or newer, and `uv` (for pinned formatters). Run
`make doctor` to check what is installed on your host.

On Linux, install the SDL3 development headers for X11/Wayland and ALSA/PipeWire (`libx11-dev`,
`libxext-dev`, `libxrandr-dev`, `libxcursor-dev`, `libxi-dev`, `libxfixes-dev`, `libxss-dev`,
`libxtst-dev`, `libasound2-dev`).

## Quick build

From a clean clone:

```sh
make setup      # fetch PsyZ, SDL3, toml++, minicoro, ImGui, and bof3-decomp submodules
make debug      # build build/linux-x64/src/game/bof3 (playable Debug, -Og -g3)
make release    # build Release (-O2 -DNDEBUG)
make package    # package a standalone release archive under build/linux-x64/dist/
```

Run the game with your disc ([README](../README.md#quick-start)):

```sh
make run DISC="Breath of Fire III (USA).cue"
```

## CMake presets

Pass `PRESET=<name>` to `make` or invoke `cmake --preset <name>` directly. `make presets` lists
every preset in `CMakePresets.json`:

| Preset              | Target              | Notes                                         |
| ------------------- | ------------------- | --------------------------------------------- |
| `linux-x64`         | Linux x86_64        | Default playable native 64-bit build + tests  |
| `linux-x64-asan`    | Linux x86_64        | AddressSanitizer + UndefinedBehaviorSanitizer |
| `windows-x64-mingw` | Windows x64         | MSYS2 MinGW64 full game + tests               |
| `windows-x64-msvc`  | Windows x64         | MSVC port layers + tests                      |
| `macos-arm64`       | macOS Apple Silicon | Full game + tests                             |
| `macos-x64`         | macOS Intel         | Full game + tests                             |

Pass `-DBOF3_GAME=ON` when calling `cmake --preset` directly to include all game translation units
from `third_party/bof3-decomp` (the `Makefile` passes `BOF3_DECOMP_DIR` automatically).

## Checks and tests

| Command                                              | What it runs                                                              |
| ---------------------------------------------------- | ------------------------------------------------------------------------- |
| `make test`                                          | Unit tests that need no game data                                         |
| `make format CHECK=1`                                | Verify `clang-format`, `ruff`, and `mdformat` formatting                  |
| `make lint`                                          | `clang-tidy`, `cppcheck`, `ripwire --arch=arch_rules.txt`, and `ast-grep` |
| `make check`                                         | Format check, build, lint, tests, and `slice` when `BOF3_DISC` is set     |
| `BOF3_DISC=game.cue BOF3_TREE=extracted/ make slice` | Boot to the title screen on your disc and compare                         |

`make help` lists the remaining targets (`run`, `soak`, `diff`, `doctor`, `clean`).
