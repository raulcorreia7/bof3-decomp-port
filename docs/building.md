# Building

The port needs a 32-bit x86 toolchain (`gcc -m32` with the X11 or Wayland, Vulkan and ALSA or
PipeWire development libraries), CMake 3.28 or newer, Ninja, Python 3.11 or newer and `uv`. Run
`make doctor` to see what is missing.

From a clean clone, with [bof3](https://github.com/raulcorreia7/bof3) checked out beside it:

```sh
make setup                                  # PsyZ, SDL3, toml++ and minicoro at their pinned commits
(cd ../bof3/decomp && make setup build)     # needs your disc; builds the ELFs the port compiles from
make build                                  # build/linux-i686/src/app/bof3; BOF3_DECOMP_DIR=<decomp> if it is elsewhere
```

Without a built decomp, `make build` builds the port's layers and tests only.
`build/linux-i686/src/app/bof3` runs your disc ([README](../README.md#run)). `make release` builds
an optimised, stripped `build/release`; `make debug` builds `build/debug`. For native 64-bit port
layers and tests, use `cmake --preset linux-native64` (or `win64-msvc` / `macos-arm64`). Windows
32-bit uses `cmake --preset windows-mingw32` or `make build TOOLCHAIN=cross/i686-mingw.cmake`
(MinGW-w64).

## Check

| command                                              | what it runs                                                      |
| ---------------------------------------------------- | ----------------------------------------------------------------- |
| `make test`                                          | the tests that need no game data                                  |
| `make check`                                         | format, build, lint, tests; the slice too when `BOF3_DISC` is set |
| `BOF3_DISC=game.cue BOF3_TREE=extracted/ make slice` | boot to the title on your disc and compare it                     |

`make help` lists the other verbs (`soak`, `diff`, `missing`, `shims`).
