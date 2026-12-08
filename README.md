# bof3-decomp-port

*Breath of Fire III* (PlayStation, USA) compiled as a native 64-bit PC program.

Out of the box it plays like the original console release in game logic, timing, visuals, and sound.
Optional comfort features sit around the game and stay off by default unless you turn them on.

The executable compiles the byte-matching C source from
[bof3-decomp](https://github.com/raulcorreia7/bof3-decomp) directly for 64-bit Linux, Windows, and
macOS. No game data, BIOS, or copyrighted assets are included; you supply your own US disc.

## For gamers

### What you need

- Your own copy of the US PlayStation release (`SLUS-00422`): either a `.cue` sheet with its `.bin`
  tracks, or an extracted folder holding `SYSTEM.CNF`, `SLUS_004.22`, and `BIN/`.
- A 64-bit PC running Linux (`x86_64`), Windows (`x64`), or macOS (`arm64` or `x86_64`).

### Quick start

1. Launch `bof3`.
1. On first run, drag and drop your `.cue` file or extracted disc folder onto the launcher window,
   or press `Enter` to browse for a `.cue` image (`F` for a folder).
1. `bof3` verifies the disc is `SLUS-00422`, remembers its path in `bof3.toml`, and boots the game.

You can also pass the disc on the command line or place it beside the executable:

```sh
bof3 "Breath of Fire III (USA).cue"   # pass a .cue image directly
bof3 --disc /path/to/extracted        # pass an extracted folder
bof3                                  # uses the disc beside bof3, in cwd, or in bof3.toml
bof3 --doctor                         # check disc, mods, saves, audio, and video setup
```

**Portable mode.** Create an empty `portable.txt` file next to `bof3` to keep `bof3.toml`, logs,
memory cards, save states, and screenshots in the same folder as the executable instead of your user
config directory.

### Controls and prompts

Any SDL3 gamepad works as soon as you plug it in, and you can connect or disconnect controllers
while playing. On-screen button prompts use CC0 PromptFont glyphs that switch automatically between
PlayStation, Xbox, and Switch layouts (or you can pick a style in the overlay).

- **Keyboard defaults:** Arrow keys for the D-pad; `Z` Cross, `X` Circle, `A` Square, `S` Triangle;
  `Q` L1, `W` R1, `1` L2, `2` R2, `3` L3, `4` R3; `Return` Start, `Backspace` Select.
- **Gamepad extras:** Left stick maps to 8-way D-pad input, right stick turns the camera
  (`L1`/`R1`), and analog triggers map to `L2`/`R2`.
- Every keyboard and gamepad binding can be changed live in the overlay or in `bof3.toml`. See
  [docs/settings.md](docs/settings.md) for the full table.

### In-game overlay, radial menu, and shortcuts

| Action                                                     | Keyboard                             | Gamepad                    |
| ---------------------------------------------------------- | ------------------------------------ | -------------------------- |
| Open in-game overlay                                       | `Escape`                             | `Guide` or `L3+R3`         |
| Quick radial menu (with fast-forward speed wheel)          | `G`                                  | Hold `R3`                  |
| Fast-forward (hold or toggle)                              | `Tab`                                | Rebindable                 |
| Cycle fast-forward speed (`2x`, `3x`, `4x`, `8x`, `Max`)   | `Shift+Tab`                          | Via radial menu            |
| Save states (10 slots: `slot_1.b3s` to `slot_10.b3s`)      | `F5` save, `F7` load, `F2`/`F3` slot | Via radial menu or overlay |
| Rewind                                                     | Hold `F4`                            | Via radial menu            |
| Performance and frametime HUD (`Compact`, `Graph`, `Full`) | `F8`                                 | Rebindable                 |
| Save PNG screenshot                                        | `F12`                                | Via radial menu            |
| Toggle borderless fullscreen                               | `F11` or `Alt+Return`                | Via overlay                |

### Visuals and audio

Open the overlay to switch between four one-click visual presets or tune individual options:

- **Visual presets:** `Faithful` (1x native with original PS1 dithering), `Sharp` (clean pixel
  scaling), `Smooth` (higher internal resolution with filtered 3D textures), and `CRT` (CRT display
  shader).
- **Display shaders and enhancements:** Choose `Off`, `Scanlines`, `CRT`, or `LCD` shaders; scale
  internal resolution up to `8x`; pick `Nearest`, `Bilinear`, or `Sharp Bilinear` 3D texture
  filtering; toggle 24-bit color and flash reduction.
- **Audio controls:** Adjust Master, Music, and SFX volumes independently, mute on focus loss or
  during fast-forward, and pick an audio latency target (`Low` 25 ms, `Balanced` 35 ms, or `Safe` 50
  ms).
- **Memory cards:** Saved as standard PlayStation `.mcr` files (`card1.mcr` and `card2.mcr`) that
  stay byte-compatible with PlayStation emulators.

### Troubleshooting

| Message or symptom                            | Fix                                                                                       |
| --------------------------------------------- | ----------------------------------------------------------------------------------------- |
| `the game disc was not found`                 | Drop the `.cue` or extracted folder on the launcher, pass `--disc`, or set `[disc] path`. |
| `is not the expected disc: <file> is missing` | Point at the `.cue` file or the folder holding `SYSTEM.CNF`, `SLUS_004.22`, and `BIN/`.   |
| `is not the one on SLUS-00422`                | Wrong region or bad dump. Use a clean dump of the US release (`SLUS-00422`).              |
| `bof3.toml is malformed; not rewriting it`    | Fix the TOML syntax or delete `bof3.toml` to regenerate defaults.                         |
| `keybindings: unknown key name 'X'`           | Use an [SDL key name](https://wiki.libsdl.org/SDL3/SDL_Scancode) under `[input.keys]`.    |
| Audio crackles or stutters                    | Switch Audio Latency Target to `Safe` (50 ms) in the overlay or run `bof3 --doctor`.      |

## For modders

### Loose file overrides (`mods/`)

You can replace individual disc files without repacking your `.cue`/`.bin` image. The `OverrideDisc`
layer wraps your untouched retail disc and serves matching loose files from a `mods/` folder.

`bof3` checks for a mods directory in this order:

1. `--mods /path/to/mods` on the command line
1. `mods/` next to your `.cue` file (or extracted disc folder)
1. `mods/` inside your `bof3` settings directory

Mirror the disc's relative paths inside `mods/` (for example `mods/BIN/ETC/GAME.EMI` or a custom
`.STR` / `.XA` stream). Run `bof3 --doctor` to verify how many override files `bof3` detected.

### Save export and import CLI

`bof3` can export a Breath of Fire III save slot from a PlayStation `.mcr` memory card to an
editable TOML or JSON file, and import an edited file back with its checksum recalculated:

```sh
bof3 save export card1.mcr save_slot1.toml --slot 1 --format toml
bof3 save export card1.mcr save_slot1.json --slot 1 --format json
bof3 save import card1.mcr save_slot1.toml --slot 1
```

## For developers

### Four-layer architecture

The port is split into four flat libraries under `src/`. Each library declares a CMake
`FILE_SET HEADERS` interface, and `arch_rules.txt` enforces strict downward dependencies via
`ripwire . --arch=arch_rules.txt`.

```mermaid
flowchart TD
    game["game (bof3 C units, EMI loader, entry)"]
    engine["engine (Machine, FrameClock, overlay, save CLI, mods)"]
    psx["psx (PS1 RAM/arenas, SDL3 GPU, SPU/XA, CD, OverrideDisc)"]
    psyq["psx/psyq (clean-room C ABI headers)"]
    core["core (logging, fs, endian, crc32, platform)"]

    game --> engine
    game --> psx
    game --> psyq
    game --> core
    engine --> psx
    engine --> psyq
    engine --> core
    psx --> psyq
    psx --> core
```

### Three-thread runtime budget

`bof3` keeps frame pacing steady with a three-thread split:

1. **Main thread:** Owns the SDL3 window, GPU presentation, input polling, ImGui overlay, and the
   cooperative game coroutine (`minicoro`), paced by the rational `FrameClock`.
1. **Audio callback thread:** Pulls mixed SPU and XA-ADPCM samples from a lock-free ring buffer and
   applies Hermite resampling directly in SDL3's audio pull callback.
1. **Disk worker thread (`DiskWorker`):** Flushes save states, PNG screenshots, and `.mcr` memory
   card writes asynchronously so disk I/O never stalls a frame.

### Building and testing

The build uses CMake + Ninja driven by `CMakePresets.json` and thin `Makefile` wrappers.

```sh
make setup      # fetch PsyZ, SDL3, toml++, minicoro, ImGui, and bof3-decomp submodules
make debug      # build playable Debug binary and verify public header sets (default: linux-x64)
make release    # build Release (-O2 -DNDEBUG) binary
make test       # run unit tests (no disc required)
make lint       # run clang-tidy, cppcheck, ripwire architecture rules, and ast-grep
make package    # build a standalone release archive via CPack
make help       # list all targets and variables
```

Available CMake presets: `linux-x64` (default), `linux-x64-asan`, `windows-x64-mingw`,
`windows-x64-msvc`, `macos-arm64`, and `macos-x64`. Pass `PRESET=<name>` to `make` or run
`cmake --preset <name>`. See [docs/building.md](docs/building.md) for platform prerequisites.

### Lockstep parity verification

`tools/reference/lockstep.py` compares headless native runs (`bof3 --headless --digest-log ...`)
against the reference PS1 interpreter across five hardware state domains (`ram`, `scratchpad`,
`vram`, `spu_ram`, and `audio_pcm`) on every VBlank and bisects the exact first frame that diverges.
See [docs/observe.md](docs/observe.md) and [docs/porting.md](docs/porting.md) for headless capture
and divergence workflows.

## Documentation

- [docs/settings.md](docs/settings.md): `bof3.toml` reference, command-line flags, controls, and
  saves.
- [docs/building.md](docs/building.md): prerequisites, CMake presets, and check commands.
- [docs/architecture.md](docs/architecture.md): layer contracts, memory arenas, rendering, and code
  style.
- [docs/porting.md](docs/porting.md): adding a platform preset and bisecting parity differences.
- [docs/observe.md](docs/observe.md): headless runs, input scripts, digest logs, and reports.
- [docs/qol.md](docs/qol.md): quality-of-life design principles and feature catalogue.
- [docs/compat-headers.md](docs/compat-headers.md): clean-room PsyQ compatibility headers.
- [CONTRIBUTING.md](CONTRIBUTING.md) and [CHANGELOG.md](CHANGELOG.md): contribution rules and
  release history.

## Legal

This is a fan project and is not affiliated with or endorsed by Capcom or Sony. *Breath of Fire*
belongs to Capcom. Third-party licences are listed in [NOTICE](NOTICE).
