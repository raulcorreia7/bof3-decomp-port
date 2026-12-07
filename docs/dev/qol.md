# Quality of life

The reviewed catalogue: each item with a verdict, where it lives and its risk to faithfulness. It
starts only after the game runs.

Corrections against what PsyZ and SDL3 do today:

- Perspective-correct texturing and sub-pixel vertices: the game builds its packets in C with 16-bit
  integer screen coordinates from libgte, so PsyZ never sees the fractions. It needs a side channel
  from libgte to the GPU adapter (PGXP-style), not only a PsyZ option.
- Dithering: PsyZ has AUTO and OFF; "24-bit colour output" is the same switch (OFF draws without the
  15-bit dither).
- Instant loading: the port delivers CD sectors from its VSync hook at the drive's rate; a faster
  rate is one number there, but XA and movie timing stay at 1x.

Rule for every item: off or neutral by default unless marked DEFAULT; lives in an adapter (never in
game logic) unless marked PATCH; the 1x faithful comparison always runs with everything off.
Verdicts: IN = build it; OPT = build, off by default; ASK = changes how the game plays, owner
decides; LATER = belongs to the modding repo; NO = not for a faithful port.

## Picture

| Item                                                                   | Seen in                   | Verdict                      | How / risk                                                                                              |
| ---------------------------------------------------------------------- | ------------------------- | ---------------------------- | ------------------------------------------------------------------------------------------------------- |
| Integer / aspect-correct scaling, borderless fullscreen, hi-DPI, vsync | every port                | IN, DEFAULT                  | SDL3/PsyZ settings                                                                                      |
| Internal resolution 2x–8x                                              | DuckStation, PC remasters | OPT                          | PsyZ multiplier; VRAM-reading effects must stay correct or fall back to 1x                              |
| Dithering on/off, 24-bit colour output                                 | emulators                 | OPT                          | PsyZ option; dither on = faithful                                                                       |
| Texture filtering (bilinear / xBR-style)                               | emulators, some remasters | OPT                          | sprites are pixel art — default nearest; filter can blur text                                           |
| Perspective-correct texturing, sub-pixel vertices (no wobble)          | PGXP, remasters           | OPT                          | needs precise vertices through libgte → PsyZ; verify per scene                                          |
| Widescreen 16:9 in 3D scenes                                           | remasters                 | OPT (goal)                   | projection + culling extents; 2D/menus stay 4:3; per-scene fallback; PATCH where the game culls for 4:3 |
| Ultrawide / arbitrary aspect                                           | modern ports              | LATER                        | after 16:9 is proven                                                                                    |
| CRT / scanline / LCD shaders                                           | collections               | OPT, low priority            | post-process on the final image only                                                                    |
| Smooth 60 fps (interpolated)                                           | some remasters            | LATER                        | game logic is 30/60-locked; interpolation needs object tracking — not faithful-cheap                    |
| Borders / wallpapers for 4:3                                           | collections               | OPT                          | image file beside the config                                                                            |
| Screenshot key, photo-clean capture (native + scaled)                  | every port                | IN                           | adapter                                                                                                 |
| Skip / shorten logo and intro movies                                   | every port                | IN (skip key), DEFAULT plays | the logo program is skipped today — make it a real option                                               |

## Sound

| Item                                                | Verdict | How / risk                                 |
| --------------------------------------------------- | ------- | ------------------------------------------ |
| Master / music / effects volume, mute on focus loss | IN      | mixer at the adapter (SPU output groups)   |
| Output device choice, latency setting               | IN      | SDL3                                       |
| Reverb / interpolation quality options              | OPT     | only what PsyZ exposes; default = faithful |
| Replacement / remastered music packs                | LATER   | modding repo                               |

## Controls

| Item                                                                                                | Verdict                | How / risk                                                                                                         |
| --------------------------------------------------------------------------------------------------- | ---------------------- | ------------------------------------------------------------------------------------------------------------------ |
| Any gamepad, hot-plug, auto-map, keyboard                                                           | IN, DEFAULT            | SDL3 gamepad API                                                                                                   |
| Rebinding (config + in-window overlay), multiple pads, per-pad profiles                             | IN                     | settings seam                                                                                                      |
| Button prompts shown for the connected pad (Xbox/PlayStation/Switch glyphs)                         | OPT                    | the game draws PS glyphs from its own font — replacing them is an asset change: PATCH/asset swap, default original |
| Analog stick → movement with dead-zone options; right stick → camera rotation (the game uses L1/R1) | OPT                    | input mapping only, no logic change                                                                                |
| Vibration                                                                                           | IN if the game uses it | SDL3 rumble from libpad calls                                                                                      |
| Turbo / hold-to-repeat for confirm                                                                  | OPT                    | input adapter                                                                                                      |
| Mouse support in menus                                                                              | NO                     | changes the UI model                                                                                               |

## Time savers (the items remasters are loved for)

| Item                                                                | Seen in                               | Verdict     | How / risk                                                                                                                 |
| ------------------------------------------------------------------- | ------------------------------------- | ----------- | -------------------------------------------------------------------------------------------------------------------------- |
| Fast-forward 2x/3x/4x (hold or toggle), separate battle-only option | FF7/8/9, Chrono Cross, SaGa remasters | OPT         | run more game frames per shown frame; audio pitch-kept or muted while active; never patches logic                          |
| Instant loading                                                     | all                                   | IN, DEFAULT | CD timing shortened where the game does not depend on it (measure: some scenes sync to CD/XA)                              |
| Faster text / instant text                                          | remasters                             | OPT         | fast-forward bound to dialogue, or the game's own message-speed option at maximum; anything beyond is ASK                  |
| Skip seen cutscenes                                                 | modern ports                          | ASK         | needs scene knowledge; safe form = fast-forward only                                                                       |
| Auto-save on area change + suspend/resume on quit                   | remasters                             | OPT         | a save STATE of the port (RAM snapshot), not a game save — cannot corrupt cards                                            |
| Save states (several slots), rewind (short buffer)                  | collections, emulators                | OPT         | snapshot of mapped RAM + adapter state; labelled "not a game save"                                                         |
| Encounter rate off / battle assist / max money                      | FF remaster "boosters"                | ASK         | changes how the game plays; if yes: memory options clearly marked as cheats, never on by default, noted in the save export |
| Run by default / always-run toggle                                  | remasters                             | OPT         | input adapter holds the run button                                                                                         |
| Fishing / minigame assists                                          | —                                     | NO          | gameplay change; modding repo                                                                                              |

## Saves and data

| Item                                                                 | Verdict     | How / risk                                                     |
| -------------------------------------------------------------------- | ----------- | -------------------------------------------------------------- |
| Memory-card images byte-compatible with emulators; import/export     | IN, DEFAULT | Saves seam, .mcr                                               |
| Friendly text export/import (TOML or JSON), checksums fixed, backups | IN          | generated from the decomp's save record                        |
| More than 2 cards / unlimited slots, per-profile cards               | OPT         | Saves seam backend                                             |
| Cloud-folder friendly layout (one folder, atomic writes)             | IN          | atomic rename on write                                         |
| In-game save anywhere                                                | ASK         | game change; the save-state feature covers the need faithfully |

## Comfort and access

| Item                                                                           | Verdict           | How / risk                                         |
| ------------------------------------------------------------------------------ | ----------------- | -------------------------------------------------- |
| Pause on focus loss, pause key, soft reset, quit confirm                       | IN, DEFAULT       | app                                                |
| In-window settings overlay (pad or keyboard driven)                            | IN                | drawn above the game image; game never sees it     |
| Per-user or portable data, zero-setup first run, `--doctor`                    | IN, DEFAULT       | app                                                |
| Clear error messages, crash file                                               | IN, DEFAULT       | log seam                                           |
| Language / region: other disc regions (PAL, JP)                                | LATER             | needs those builds matched in the decomp first     |
| Colour-blind / flashing-effect reduction filters                               | OPT, low priority | post-process; cannot alter game effects faithfully |
| Speedrun-friendly: frame counter, input display, deterministic RNG seed option | OPT, low priority | overlay only                                       |
| Achievements                                                                   | LATER             | modding repo                                       |
| Bestiary / item tracker / missable warnings, new UI                            | LATER             | modding repo                                       |
| HD textures, new fonts, re-translation, rebalance                              | LATER             | modding repo                                       |

## Order to build (after the game runs)

1. With "just works": picture basics, pads + rebinding, volumes, pause/reset/quit, instant loading,
   screenshots.
1. Fast-forward, internal resolution, dithering toggle, save states + suspend, card import/export +
   text export.
1. Widescreen, perspective-correct / sub-pixel, filters, always-run, analog options, overlay polish.
1. Whatever of the ASK rows the owner approves.

## Owner decisions (ASK rows)

Boosters (no encounters, battle assist, money) · skip seen cutscenes · instant text beyond the
game's own option · in-game save anywhere. Recommendation: fast-forward and save states cover the
same needs without changing the game; leave the four out of the faithful port and give them to the
modding repo.
