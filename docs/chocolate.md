# `bof3-classic`

Absolute-fidelity PlayStation 1 frontend for *Breath of Fire III* with zero optional behaviour.
Enhancements (`bof3_engine`, overlay UI, cheats, rewind, save states, settings table, `toml++`,
`stb`, `ui2d`, `lz4`) are never linked.

## One source, two targets

- **PlayStation 1 (`bof3-classic-psx`):** The authentic PS1 binary is built directly from the same
  game sources in `third_party/bof3-decomp` and verified against all 428 original images via
  `make bof3-classic-psx` (or `cmake --build --preset linux-x64 --target bof3-classic-psx`) when the
  MIPS toolchain and original disc are present. On PS1 hardware none of the host layer exists: the
  program runs directly on the console hardware and BIOS.
- **Native (`bof3-classic`):** The same decompiled game code runs over the shared PSX machine and a
  thin host layer.

## Tested faithfulness contract

Every default is fixed at hardware behaviour and guarded by an automated test or boundary check:

| Area                  | Hardware behaviour                                                                                     | Source                                   | Guard                                    |
| --------------------- | ------------------------------------------------------------------------------------------------------ | ---------------------------------------- | ---------------------------------------- |
| Resolution & sampling | 1x VRAM (`internal_res = 1`), nearest output & texture sampling, no post filters                       | PSX-SPX GPU                              | `chocolate_test`                         |
| Aspect ratio          | Exact PS1 visible area PAR (`128/105` for NTSC 320x240, `2560/2800 * 4/3`)                             | PSX-SPX GPU Video Timings + ITU-R BT.601 | `chocolate_test`                         |
| Colour & dithering    | 15-bit RGB555 output; 4x4 Bayer dithering obeys GP0 `E1h` bit 9 (`PSYZ_DITHER_AUTO`)                   | PSX-SPX GP0 `E1h`                        | `chocolate_test`, `gpu_conformance_test` |
| Frame pacing          | Progressive NTSC `59.826 Hz` (`29913/500`) / PAL `50 Hz`, machine-time paced (`kVsyncOff`)             | PSX-SPX GPU Video Timings                | `chocolate_test`, `engine_test`          |
| HBlank / `VSync(1)`   | Deterministic GPU-cycle HBlank model (`3413` NTSC / `3406` PAL cycles/line, reaches `>= 0xF1`)         | PSX-SPX GPU Timings                      | `chocolate_test`, `audio_cd_vsync_test`  |
| Audio                 | 44.1 kHz stereo SPU (Gaussian interp, reverb, noise, PMON, sweep, capture), no host low-pass           | PSX-SPX SPU                              | `chocolate_test`, `audio_test`           |
| CD-ROM                | Modelled 1x/2x seek & sector cadence (`fast_cd_load = false`)                                          | PSX-SPX CD-ROM                           | `chocolate_test`, `audio_cd_vsync_test`  |
| Memory cards          | Standard 128 KB raw images (`card1`/`card2`), hardware VBlank latency                                  | PSX-SPX Memory Card                      | `chocolate_test`, `memcard_test`         |
| Input                 | Digital pad (`0x41`) on port 1, fixed keyboard + gamepad + mobile touch pad, no turbo                  | PSX-SPX Controllers                      | `chocolate_test`                         |
| CLI & config          | Only `[DISC]`, `--fullscreen`, `--version`, `--help`; only `disc`, `card1`, `card2`, `fullscreen`      | Scope contract                           | `chocolate_test`                         |
| Link & layer boundary | No `bof3_engine`/cheats/rewind/UI2D/ImGui; no `<SDL3/...>` above frontend; `src/chocolate` \<= 440 LOC | `arch_rules.txt`                         | `chocolate_symbol_check`, `make lint`    |

## Host policies (where host hardware differs)

- **Display refresh != 59.826 Hz:** Pace strictly to deterministic machine time via `psx::PacedLoop`
  (`kVsyncOff`), never to host display VSync.
- **Audio device rate != 44.1 kHz:** SPU renders natively at 44.1 kHz; resampling occurs only at the
  host audio device boundary (`psx::AudioOut`).
- **Touch-only devices (iOS / Android):** A fixed minimal on-screen PS1 pad is active only on touch
  input when no physical controller is connected, and costs nothing otherwise.
- **Single GPU backend & shader set:** `src/frontend/gpu_sdl3_device.cpp` requests SDL3's Vulkan
  driver everywhere with SPIR-V shaders only (Linux, Windows, Android natively; macOS and iOS via
  bundled MoltenVK, Apache-2.0 — see `NOTICE`). If an Apple target cannot ship MoltenVK, the
  smallest fallback is SDL's Metal driver with shaders cross-compiled from the same SPIR-V at build
  time (`SDL_shadercross` / `spirv-cross`), with no second hand-written shader set.

## What a new platform must implement

`src/chocolate`, `src/machine`, `src/game`, `src/psx`, `src/core`, and `src/platform` never include
SDL headers (enforced by `arch_rules.txt`). Bringing `bof3-classic` to another OS or console
requires implementing only these narrow host interfaces (SDL3 is the first implementation):

- **Video (`psx::IVideo`, `src/psx/video.h`; presentation controls in
  `src/frontend/video_sdl3.h`):** VRAM transfers, GP0 primitives, display mode/range, and 1x nearest
  presentation.
- **Audio (`psx::AudioOut`, `src/frontend/audio_out.h`):** 44.1 kHz stereo PCM sink with
  device-boundary resampling.
- **Input (`psx::DefaultPadHost`, `src/frontend/pad_input.h`):** Port-1 digital button mask
  (`psx::PadBit`) plus quit and fullscreen triggers.
- **Window, events & time (`src/frontend/host.h`, `src/platform/platform.h`):** Event pump,
  fullscreen toggle, monotonic clock / sleep (`psx::PacedLoop`), and sandbox-safe executable/pref
  paths.
- **Storage (`psx::ICardStore`, `src/psx/memcard.h`; `src/core/fs.h`):** Read-only disc access and
  atomic 128 KB memory card persistence.

On the PSX itself (`bof3-classic-psx`), none of these interfaces exist: the game runs directly on
hardware and BIOS.

## Link graph

```mermaid
flowchart LR
    choc[bof3-classic] --> game[bof3_game + bof3_code]
    choc --> machine[bof3_machine]
    choc --> frontend[bof3_frontend: host, pad_input, gpu_sdl3, audio_out]
    machine --> psx[bof3_psx + bof3_psx_backend] --> core[bof3_core] --> platform[bof3_platform]
```

## Build and run

```sh
# Native (Linux/Windows/macOS/Android/iOS presets in CMakePresets.json)
cmake --preset linux-x64 && cmake --build --preset linux-x64 --target bof3-classic -j
./build/linux-x64/bof3-classic /path/to/"Breath of Fire III (USA).cue"

# Authentic PlayStation 1 binary (requires MIPS toolchain + disc in third_party/bof3-decomp)
make bof3-classic-psx
```

Optional `chocolate.cfg` (next to the binary or in the user config directory) accepts only four
keys: `disc`, `card1`, `card2`, and `fullscreen`.
