# Changelog

All user-visible changes to the port. The format follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and versions follow
[Semantic Versioning](https://semver.org/spec/v2.0.0.html).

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

- Two builds from one source: `bof3`, the port with its additions, and `bof3-chocolate`, a faithful
  PlayStation frontend with no optional behaviour, fixed resolution, pacing, audio, CD and memory
  card timing at hardware values ([docs/chocolate.md](docs/chocolate.md)). Both ship in every
  release for Linux x64, Windows x64 and macOS arm64.

- An in-game menu with save states in several slots, live rewind (`gameplay.rewind_enabled`),
  fast-forward at 2x, 3x, 4x, 8x or uncapped, held or toggled (`gameplay.fast_forward_speed`,
  `gameplay.fast_forward_mode`, `gameplay.mute_fast_forward`), suspend on quit
  (`gameplay.suspend_on_quit`), and a six-wedge radial quick menu configured under `[radial]`.

- Crash-safe play: a rolling backup state every `gameplay.crash_backup_minutes` (default 5, 0 turns
  it off), written in the background, and an offer to resume from it after a crash.

- Fast story (`gameplay.fast_story`, also on the radial menu): message text appears at once and
  dialogue that asks no question advances by itself.

- Widescreen rendering (`video.widescreen = "16_10" | "16_9" | "21_9"`) and aspect modes
  (`video.aspect = "display" | "integer" | "fill" | "crop_16_9"`).

- Picture options: scaling filters (`video.present_shader`), texture filtering
  (`video.tex_3d_filter`), xBRZ-style texture upscaling (`video.texture_scale`), FXAA and CRT passes
  (`video.post_filter`), dithering and 24-bit colour (`video.dither`, `video.color_24bit`), flash
  reduction (`video.flash_reduction`), and a performance HUD with four layouts
  (`video.metrics_hud_mode`).

- Sound options: master, music and effects volume, output device, latency, an analog-style low-pass
  filter, mute or pause when the window loses focus, and `--mute-audio` (`[audio]`).

- Optional cheats under `[cheats]`, all off by default: no random encounters and multipliers for
  experience, zenny and item drops.

- Comfort options: on-screen input display (`gameplay.input_display`), controller glyph style
  (`gameplay.glyph_style`), turbo confirm (`gameplay.turbo_confirm`), and a Developer tab with a
  debug console (`gameplay.developer_mode`).

- Opt-in fast CD loading (`gameplay.fast_cd_load`) that shortens ordinary reads but keeps streamed
  music and movies at the drive's rate.

- `--vanilla` runs the console without the port's additions and ignores `bof3.toml`.

- Memory cards are standard 128 KB `.mcr` images that emulators read (`[saves] card1`, `card2`).

- A flight recorder: a crash, hang or sanitizer report leaves a bundle with the log tail, build
  information and a backtrace beside the log.

- `bof3 --version` prints the release version as well as the commit and build type.

### Changed

- Menu values line up in one column per page, sliders leave their labels whole, and long values end
  in an ellipsis. PlayStation prompts and the input display draw ✕ ○ □ △ and pad icons instead of
  letters. The aspect ratio's display mode reads Native.
- The game runs from native code at every overlay load instead of faulting into it.
- Memory-mapped RAM and the scratchpad sit at their PS1 addresses on Linux and Windows.
- The game runs as native 64-bit code on Linux, Windows and macOS, with no PS1 code blobs loaded at
  run time.
- Frame pacing follows the PS1's progressive NTSC rate (59.826 Hz) from machine time, independent of
  the display's refresh rate; fast-forward runs several machine frames per presented frame.
- The CD drive keeps the PS1's 1x and 2x read rate and seek times by default, the logo movie is
  paced like the console's, and memory card reads and writes take as many frames as on hardware.
- The in-game menu, HUD and radial menu are drawn by the port itself instead of Dear ImGui.
- Rewind history is compressed and capped at 32 MB.
- Windows release binaries are fully static and need no MinGW DLLs.

### Fixed

- Enhanced visual presets preserve the selected widescreen mode. Automatic widescreen adapts to
  drawable size, with a fixed 18:9 option and separate widescreen-enabled native game objects.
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
- Textures sample, wrap and round polygon UVs like the PS1 GPU, which removes seams and flicker;
  5-bit fades, semi-transparency and dithering match hardware.
- Music and sound: loop counts, sustain pedal, sequence volume, note-off and XA stepping follow the
  retail libsnd; reverb no longer carries a DC bias, and audio no longer drifts against the video.
- Crashes in battle, menus and area loads on 64-bit hosts.
- Gamepad hot-plug no longer stalls a frame, and Steam's overlay chords no longer reach the game.
- The macOS build.

[unreleased]: https://github.com/raulcorreia7/bof3-decomp-port/commits/main
