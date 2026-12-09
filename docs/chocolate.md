# `bof3-chocolate`

`bof3-chocolate` is a minimal, faithful PlayStation 1 port of *Breath of Fire III* in the spirit of
Chocolate Doom. It is a second executable built from the same machine (`bof3_machine`, `bof3_psx`,
`bof3_game`, `bof3_code`) with its own minimal frontend (`src/chocolate/`). The enhancement layer
(`bof3_engine`, UI, overlays, cheats, rewind, save states, settings table, feature registry) is not
linked into the binary at all rather than merely disabled at runtime.

## Faithfulness checklist

- **Native 1x frame presentation:** 320x240 (or whatever display rectangle the game sets via
  `PutDispEnv`) rendered at 1x internal resolution and presented aspect-correct (4:3) or
  integer-scaled with nearest-neighbour sampling only. No post shaders, scanlines, CRT/LCD filters,
  3D texture filtering, 24-bit colour override, flash reduction, or widescreen hacks.
- **Console VBlank pacing:** locked to the PlayStation VBlank rate (NTSC 60000/1001 Hz, PAL 50 Hz)
  via `core::FrameClock`. No fast-forward, slow-motion, or uncapped play modes.
- **Original CD and audio behaviour:** real 1x/2x CD-ROM sector delivery (`fast_cd_load` permanently
  off), original XA-ADPCM and SPU mixing, and standard 44.1 kHz stereo playback through
  `psx::AudioOut`.
- **Original controls:** PlayStation digital pad (`0x41`) on port 1 via SDL3 gamepad hotplug/polling
  plus a fixed keyboard map (arrows for D-Pad, `Z`/`X`/`A`/`S` for Cross/Circle/Square/Triangle,
  `Q`/`W`/`E`/`R` for L1/R1/L2/R2, `Enter` for Start, `Right Shift`/`Backspace` for Select).
- **Memory-card saves only:** raw 128 KB PlayStation memory-card images (`card1.mcr`, `card2.mcr`)
  in the standard format. No save states, no rewind ring, no suspend-on-quit, no crash backup, and
  no save-slot editor/TOML codec.
- **No enhancement layer:** no overlay, HUD, radial menu, metrics wall, cheats, fast story, turbo
  confirm, feature registry, settings table, Dear ImGui, `ui2d`, `stb`, `toml++`, or `lz4`.
- **Original game behaviour preserved:** retail bugs with defined PS1 behaviour are kept as
  decompiled; only host-undefined behaviour (64-bit alignment/pointer UB) is avoided through the
  decomp's `AVOID_UB` guards.

## Minimal host concessions

Only what a modern desktop OS needs to launch, display, and exit the game cleanly:

- **Window and fullscreen toggle:** resizable desktop window with `F11` or `Alt+Enter` to toggle
  fullscreen and `F10` to toggle between 4:3 aspect-correct and integer scaling (nearest sampling in
  both modes).
- **Disc path discovery:** `--disc <path>` (or positional path), `BOF3_DISC`, `chocolate.cfg`, the
  shared `bof3.toml` `[disc] path` (parsed with a tiny plain-text line scanner, no `toml++`), or
  auto-detection beside the binary / current working directory.
- **Clean quit:** `Escape` or window close cleanly flushes memory cards and shuts down SDL.
- **Tiny plain-text config (`chocolate.cfg`, 6 keys):** simple `key = value` lines with `#`
  comments: `disc`, `fullscreen`, `integer_scale`, `volume`, `muted`, `save_dir`. No key-rebinding
  UI or hot-reload file watcher.
- **Headless verification flags:** `--headless`, `--mute-audio`, `--vanilla` (accepted no-op),
  `--frames`, `--input`, `--shot`, `--dump-vram`, `--out`, and `--digest-log` so determinism and
  `tools/reference/lockstep.py` checks run directly against `bof3-chocolate`.

## Library and link graph

```mermaid
flowchart TD
    choc["bof3-chocolate (src/chocolate/)"] --> game["bof3_game (descriptor, EMI loader)"]
    choc --> code["bof3_code (decomp C90 + native BSS/overlay glue)"]
    choc --> machine["bof3_machine (Machine::Create/RunVBlank/Frame/Audio)"]
    choc --> frontend["bof3_frontend (host, gpu_sdl3, audio_out, digest_log)"]
    choc --> psx["bof3_psx (GPU/SPU/CD/kernel/memcard/disc)"]
    choc --> backend["bof3_psx_backend (PsyZ: GTE, MDEC, libapi, libsnd)"]
    choc --> sdl["SDL3::SDL3-static"]
    machine --> psx
    psx --> core["bof3_core (clock, arena, fs, hash, log, strings)"]
    core --> platform["bof3_platform (OS/file/env primitives)"]
```

### Explicitly excluded from `bof3-chocolate`

- `bof3_engine` (settings table, feature registry, overlay, HUD, radial, cheats, rewind, save
  states, crash backup/flight recorder, session observer, keybindings router, disk worker)
- `bof3_game_cheats` (`src/game/cheats.c`)
- `bof3_game_save` (`src/game/save_codec.cpp`, `bof3_toml`)
- `bof3_sim` and `bof3_sim_glue` (`src/sim/save.c`)
- `bof3_imgui` and `bof3_stb`
- `ui2d_sdl3` (`ui2d::*`), `core::Rewind` (`rewind.cpp`), `core::Codec` (`codec.cpp`), and
  `bof3_lz4` (unreferenced static-library members, verified absent by `chocolate_symbol_check`)

Architecture boundaries are enforced by `arch_rules.txt` (`deny chocolate -> engine`,
`deny chocolate -> sim`, `deny chocolate -> third_party`) and the `chocolate_symbol_check` CTest
running `nm` against the linked `bof3-chocolate` binary.
