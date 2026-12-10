# Changelog

All user-visible changes to the port. The format follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/). There is no tagged release yet.

## [Unreleased]

### Added

- Display and Sound reset their own page from Advanced; Reset All Settings opens Game Advanced.
  Hovering a menu tab focuses it.

- Native *Breath of Fire III* overlay style (`[video] ui_style = "game" | "modern"`, default `game`,
  `--ui-style`), drawing the pause menu, settings, save states, Memory Cards, boosters, radial, and
  console with the disc's own window frames, stone tiles, 8×12 pixel font, cursor, icons, and lazily
  decoded menu SFX.

- Unified CLI switches generated from the settings and option tables (`--help`, `--help-all`,
  `-V`/`--version`, `--set KEY=VALUE`, `--fullscreen`, `--windowed`, `--save-export`,
  `--save-import`, inline `--flag=value` syntax, and nearest-match typo suggestions).

- Per-channel and per-severity logging (`error`, `warn`, `info`, `debug`, `trace`, `off`),
  structured ring buffer, `--log-channel` filtering, size-capped `.previous.log` rotation beside the
  binary, and zero-evaluation-cost disabled log macros.

- Quality-of-life feature modules: battle-only fast-forward (`gameplay.battle_fast_forward`), logo
  skip (`gameplay.skip_logo`), area-change auto-save (`gameplay.auto_save_area`), and radial cheat
  action IDs (`cheats.*`).

- Link-time optimization (`BOF3_LTO=ON`) enabled for `linux-x64-release`.

- Self-contained release packaging with generated third-party notices (`tools/notices.py`, including
  `stb`), concise player quick-start `README.md`, and `tools/verify-release.sh`.

- Input router with SDL gamepad hot-plug, rebindable keyboard (`[input.keys]`) and gamepad
  (`[input.pad]`) mappings from one registry, left-stick 8-way directions with `left_deadzone` and
  `left_diagonal` settings, right-stick L1/R1 camera turn, analog triggers as L2/R2, and chord
  modifiers (`Guide` and `L3+R3`) that hide chord buttons from the game.

- First run without a terminal: when no disc is found, a window asks you to drop the disc image or
  folder on it, or press Enter to browse (F for a folder). A wrong disc gets a plain sentence that
  names the serial found and the one supported, and the choice is remembered in `bof3.toml`. A fatal
  error shows a message box with what to do and where the log is.

- A log: `bof3.log` in the user folder (the last run is kept), one sentence per event, with
  `--log-level`, `--log-file`, `-v` and `-q`, and `[log] level` in `bof3.toml`. SDL's and PsyZ's
  messages join it.

- Music: the port plays the game's own sequences (SEQ and SEP) through the one SPU mixer.

- Run from a disc image (`.cue` and `.bin`) or from the disc's extracted files; a folder picker on
  the first launch; the disc is checked against the US release.

- The window title, a window size that is remembered, and key bindings in `bof3.toml`
  (`[input.keys]`, reloaded while the game runs). A gamepad works without setup.

- `--internal-res N` for the internal resolution.

- Headless runs for testing: random input (`--seed`), `report.json`, screenshots, VRAM dumps and a
  hang watchdog ([docs/observe.md](docs/observe.md)).

- `--audio-out FILE` records the game's sound to a WAV file in step with the frames, for tests and
  for listening to a run without a window.

- The logo movie plays: picture, sound and timing equal the PS1's; Start skips it.

- Every game function has a native body; the 112 SDK copies in the logo program, which the native
  movie player replaces, are the exception.

### Changed

- Menu values line up in one column per page, sliders leave their labels whole, and long values end
  in an ellipsis. PlayStation prompts and the input display draw ✕ ○ □ △ and pad icons instead of
  letters. The aspect ratio's display mode reads Native.
- The game runs from native code at every overlay load instead of faulting into it.
- Memory-mapped RAM and the scratchpad sit at their PS1 addresses on Linux and Windows.

### Fixed

- Settings given on the command line (`--set`, `--fullscreen`, `--mute-audio`) last for that run
  only; changing any option in the menu no longer writes them into `config.toml`. Mute Output in the
  menu takes effect at once.
- Cycling the performance HUD to Off with F8 no longer crashes, and a HUD turned on after starting
  with it off shows its numbers.
- Toasts and the input display draw their whole panel while fading instead of a grey inset box.
- A save written with `--save-import` loads in the game; it was listed on the card but the game said
  "Can't open file!".
- Screenshots of a 24-bit display (movies) show the picture instead of noise; the CD's audio reaches
  the speakers (the SPU's CD volume and enable were never set).
- A new game reaches the first field map under random input (the Dauna Mine); the area setup, the
  static data of overlays, reads through null pointers and the sound and reverb state were wrong
  before.
