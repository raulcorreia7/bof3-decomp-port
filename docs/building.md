# Building

The port needs a 32-bit x86 toolchain (`gcc -m32` with the X11 or Wayland, Vulkan and ALSA or
PipeWire development libraries), CMake 3.28 or newer, Ninja, Python 3.11 or newer and `uv`. Run
`make doctor` to see what is missing.

From a clean clone, with [bof3](https://github.com/raulcorreia7/bof3) checked out beside it:

```sh
make setup                                  # PsyZ, SDL3, toml++ and minicoro at their pinned commits
make setup                                  # fetches PsyZ, SDL3, toml++, minicoro, ImGui and bof3-decomp
make build                                  # build/linux-i686/src/game/bof3 (playable Debug); make release for -O2
```

Without a built decomp, `make build` builds the port's layers and tests only.
`build/linux-i686/src/game/bof3` runs your disc ([README](../README.md#run)). Select any preset from
`CMakePresets.json` with `PRESET=...` (for example `make test PRESET=linux-x64`,
`make test PRESET=linux-x64-asan`, `cmake --preset windows-mingw32`, `windows-x64-msvc`, or
`macos-arm64`).

## Check

| command                                              | what it runs                                                      |
| ---------------------------------------------------- | ----------------------------------------------------------------- |
| `make test`                                          | the tests that need no game data                                  |
| `make lint`                                          | `clang-tidy`, `cppcheck`, `ripwire --arch`, and `ast-grep`        |
| `make check`                                         | format, build, lint, tests; the slice too when `BOF3_DISC` is set |
| `BOF3_DISC=game.cue BOF3_TREE=extracted/ make slice` | boot to the title on your disc and compare it                     |

`make help` lists the other targets (`run`, `format`, `soak`, `diff`, `doctor`, `clean`).
