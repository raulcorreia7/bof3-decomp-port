# `bof3-chocolate`

Minimal, faithful PlayStation 1 frontend for *Breath of Fire III* over the shared machine. The
enhancement layer (`bof3_engine`, overlay UI, cheats, rewind, save states, settings table, `toml++`,
`stb`, `ui2d`, `lz4`) is never linked.

## Faithfulness checklist

- **1x presentation:** native display rect at 1x internal resolution, 4:3 (`F10` toggles integer
  scaling), nearest-neighbour sampling only. Fullscreen via `--fullscreen` or `F11` / `Alt+Enter`.
- **Console pacing:** NTSC 60000/1001 Hz or PAL 50 Hz via the shared `psx::PacedLoop`
  (`core::FrameClock`).
- **Original CD, audio, and saves:** 1x/2x CD-ROM delivery, 44.1 kHz stereo via `psx::AudioOut`, raw
  128 KB memory cards (`card1.mcr`, `card2.mcr`) via `psx::ResolveSaveDir`.
- **Original controls:** PlayStation digital pad on port 1 via the shared `psx::GamepadPool` and
  `psx::kDefaultPadBindings` (arrows, `Z`/`X`/`A`/`S`, `Q`/`W`/`1`/`2`/`3`/`4`, `Return`,
  `Backspace`; `Escape` quits).
- **Minimal config (`chocolate.cfg`, 3 keys):** `disc`, `fullscreen`, `integer_scale`.
- **Headless verification:** `--headless`, `--mute-audio`, `--vanilla` (no-op), `--frames`,
  `--shot`, `--dump-vram`, `--out`, `--digest-log`.

## Link graph and guards

```mermaid
flowchart LR
    choc[bof3-chocolate] --> game[bof3_game + bof3_code]
    choc --> machine[bof3_machine]
    choc --> frontend[bof3_frontend: host, pad_input, gpu_sdl3, audio_out, digest_log]
    machine --> psx[bof3_psx + bof3_psx_backend] --> core[bof3_core] --> platform[bof3_platform]
```

Boundaries are enforced by `arch_rules.txt` (`deny chocolate -> engine/sim/third_party`) and the
`chocolate_symbol_check` CTest (verifies zero forbidden symbols and `src/chocolate/` \<= 580 lines).

## Build and run

```sh
cmake --preset linux-x64 && cmake --build --preset linux-x64 --target bof3-chocolate -j
./build/linux-x64/bof3-chocolate /path/to/"Breath of Fire III (USA).cue"
```
