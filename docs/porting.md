# Porting and parity

Two jobs: adding a new 64-bit platform preset, and finding where native execution parts ways with
the PS1.

## Adding a platform preset

Because `bof3-decomp-port` compiles as portable 64-bit C++23 and C17 (the game code in C89) with no
fixed-address memory tricks or architecture-specific thunks, adding a platform is mostly build
configuration:

1. **CMake preset.** Add a configure, build, and test preset in `CMakePresets.json` (plus a
   toolchain file under `cross/` if cross-compiling). Check: `cmake --preset <name>` configures.
1. **Core OS helpers (`src/core/`).** Verify `src/core/platform.cpp` and `src/core/fs.cpp` for user
   config paths and filesystem conventions. Check: `make test PRESET=<name>` passes.
1. **SDL3 and shaders (`src/psx/`).** Confirm SDL3 GPU (Vulkan, Direct3D 12, or Metal) and SDL3
   audio initialize on the target. Check: `make slice PRESET=<name>` boots to the title screen.
1. **Packaging.** Verify `make package PRESET=<name>` produces a self-contained archive with `bof3`.

## Lockstep parity and divergence workflow

The port is right when its hardware state matches the PS1 on every VBlank. When behavior differs,
bisect to the first diverging VBlank and fix the root cause in the layer that owns it:

1. **Capture and compare digests.** Run `tools/reference/lockstep.py` across the scenario corpus
   (`boot`, `logo`, `title`, `attract`). `--mode self` runs
   `bof3 --vanilla --headless --digest-log ...` twice and compares five state domains (`ram`,
   `scratchpad`, `vram`, `spu_ram`, `audio_pcm`) on every VBlank. `--mode reference` aligns the port
   and the reference PS1 interpreter on `display:2` (the first display enable after the logo movie,
   which the port plays natively), compares `spu_ram` and `audio_pcm` from there, and compares VRAM
   at checkpoints by pixel share; RAM layouts differ by design. Both report the first VBlank and
   domain that diverge.
1. **Reproduce with soak or input scripts.** `make soak DISC=GAME.cue` runs seeded random input
   headless and writes reports under `build/observe/soak` ([observe.md](observe.md)).
1. **Fix in the right layer.**
   - A decomp portability defect (`TARGET_PSX` or `BOF3_PORT` seam): fix upstream in `bof3-decomp`.
   - A PS1 hardware or PsyQ behavior gap (GPU, SPU, CD, kernel events, memcard): fix in `src/psx/`
     with a unit test.
   - An engine pacing, snapshot, or loader bug: fix in `src/engine/` or `src/game/` with a unit
     test.
1. **Prove it.** Re-run `lockstep.py` and `make check` to confirm the divergence is gone and no
   regression was introduced.
