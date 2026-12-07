# Building

The port needs a 32-bit x86 toolchain (`gcc -m32` with the X11 or Wayland, Vulkan and ALSA or
PipeWire development libraries), CMake 3.21 or newer, Ninja, Python 3.11 or newer and `uv`. Run
`make doctor` to see what is missing.

From a clean clone, with [bof3](https://github.com/raulcorreia7/bof3) checked out beside it:

```sh
make setup                                  # PsyZ, SDL3, toml++ and minicoro at their pinned commits
(cd ../bof3/decomp && make setup build)     # needs your disc; builds the ELFs the port compiles from
make build                                  # build/i686/bof3; BOF3_DECOMP_DIR=<decomp> if it is elsewhere
```

Without a built decomp, `make build` builds the port's layers and tests only. `make build` is a
`RelWithDebInfo` build; `build/i686/bof3` runs your disc ([README](../README.md#run)). Windows is
the `windows-x86` preset (MinGW-w64).

## Check

| command                                              | what it runs                                                      |
| ---------------------------------------------------- | ----------------------------------------------------------------- |
| `make test`                                          | the tests that need no game data                                  |
| `make check`                                         | format, build, lint, tests; the slice too when `BOF3_DISC` is set |
| `BOF3_DISC=game.cue BOF3_TREE=extracted/ make slice` | boot to the title on your disc and compare it                     |

`make help` lists the other verbs (`soak`, `diff`, `missing`, `shims`, `hacks`, `survey`).
