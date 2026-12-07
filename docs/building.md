# Building

The port needs a 32-bit x86 toolchain (`gcc -m32` with the X11 or Wayland, Vulkan and ALSA or
PipeWire development libraries), Meson 1.3 or newer (and CMake, which builds SDL3 only), Ninja,
Python 3.11 or newer and `uv`. Run `make doctor` to see what is missing.

From a clean clone, with [bof3](https://github.com/raulcorreia7/bof3) checked out beside it:

```sh
make setup                                  # PsyZ, SDL3, toml++ and minicoro at their pinned commits
(cd ../bof3/decomp && make setup build)     # needs your disc; builds the ELFs the port compiles from
make build                                  # build/meson/src/app/bof3; BOF3_DECOMP_DIR=<decomp> if it is elsewhere
```

Without a built decomp, `make build` builds the port's layers and tests only.
`build/meson/src/app/bof3` runs your disc ([README](../README.md#run)). `make release` builds an
optimised, stripped `build/release`; `make debug` builds `build/debug`. Windows is
`make build CROSS=cross/i686-mingw.ini` (MinGW-w64).

## Check

| command                                              | what it runs                                                      |
| ---------------------------------------------------- | ----------------------------------------------------------------- |
| `make test`                                          | the tests that need no game data                                  |
| `make check`                                         | format, build, lint, tests; the slice too when `BOF3_DISC` is set |
| `BOF3_DISC=game.cue BOF3_TREE=extracted/ make slice` | boot to the title on your disc and compare it                     |

`make help` lists the other verbs (`soak`, `diff`, `missing`, `shims`, `hacks`, `survey`).
