# bof3-decomp-port

Breath of Fire III (PlayStation, USA) as a native PC program.

Vanilla++ with QOL: out of the box it plays exactly like the original (game logic, timing, look,
sound) on a modern machine with no friction. The "++" is modern comfort around the game, never a
change to the game itself unless the player turns on an Assist. A feature a fan of the original
would not feel at home with is off by default or out.

Built from the [Breath of Fire III decompilation](https://github.com/raulcorreia7/bof3-decomp): the
game's code, matched byte for byte, compiled natively. It is not playable end to end yet: it boots
to the title, and under random input it runs to the first field map. What works and what does not:
[docs/status.md](docs/status.md).

## What you need

- Your own copy of the game: the disc image (`Breath of Fire III (USA).cue` with its `.bin` tracks)
  or the disc's files extracted to a folder (`SYSTEM.CNF`, `SLUS_004.22`, `BIN/`). Nothing of the
  game is included. The port checks that the disc is the US release (SLUS-00422).
- A 32-bit x86 process. Linux i686 works today (a 64-bit machine with multilib). Windows x86 is
  cross-built in CI and not yet run on a PC. macOS cannot run it
  ([why](docs/architecture.md#later-other-architectures)).
- A build: there is no download yet. [docs/building.md](docs/building.md) builds `bof3` from source.

## Run

`bof3` looks for the disc in this order: a `.cue` or folder on the command line, the folder `bof3`
is in, the current folder, then `[disc] path` in `bof3.toml`. A folder holds either one `.cue` or
the extracted files.

```sh
bof3 "Breath of Fire III (USA).cue"   # or drop the .cue on bof3
bof3 --disc /path/to/extracted        # a folder with SYSTEM.CNF, SLUS_004.22 and BIN/
bof3                                  # the disc sits beside bof3 or in the current folder
```

On a first launch with no disc found, `bof3` opens a folder picker and remembers your choice in
`bof3.toml`.

## First run

- Keyboard: arrows are the d-pad; `X` cross, `D` circle, `Z` square, `S` triangle; `Q` L1, `W` L2,
  `E` R2, `R` R1; `Return` start, `Backspace` select. A connected gamepad works without setup.
  Rebind keys in [docs/settings.md](docs/settings.md).
- The window size is remembered. `bof3.toml` lives in the user's config folder, or beside `bof3`
  when a `portable.txt` or a `bof3.toml` is there.
- Memory cards and an in-game overlay are not in the port yet.

## Troubleshooting

| You see                                             | Do                                                                                  |
| --------------------------------------------------- | ----------------------------------------------------------------------------------- |
| `the game disc was not found`                       | Pass the `.cue` or the folder (see Run), or set `[disc] path`.                      |
| `is not the expected disc: <file> is missing`       | Point at the folder that holds `SLUS_004.22` and `BIN/`, or at the `.cue`.          |
| `is not the one on SLUS-00422`                      | A wrong region, another release or a bad dump. Use the US disc.                     |
| `bof3.toml is malformed; not rewriting it`          | Fix the TOML or delete the file.                                                    |
| `keybindings: unknown key name 'X'`                 | Use an [SDL key name](https://wiki.libsdl.org/SDL3/SDL_Scancode) in `[input.keys]`. |
| `PsyZ cannot read the CUE sheet`                    | Keep the `.cue` with the `.bin` files it names.                                     |
| `cannot install the call redirect on this platform` | The port needs a 32-bit x86 process (see What you need).                            |

## More

- [docs/settings.md](docs/settings.md): `bof3.toml`, command-line options, controls.
- [docs/building.md](docs/building.md): build and test from a clean clone.
- [docs/architecture.md](docs/architecture.md) and [docs/porting.md](docs/porting.md): how it works,
  a new platform, finding where it parts from the PS1.
- [CONTRIBUTING.md](CONTRIBUTING.md), [CHANGELOG.md](CHANGELOG.md): how to change it, what changed.
- [docs/status.md](docs/status.md): the checklist. [docs/observe.md](docs/observe.md): headless runs
  and reports. [docs/qol.md](docs/qol.md): the quality-of-life catalogue.

This is a fan project, not affiliated with or endorsed by Capcom or Sony. *Breath of Fire* belongs
to Capcom. PsyZ's terms apply to what it contributes (MPL-2.0 library sources, MIT tools, no licence
for `psyz/include`); toml++ is MIT; minicoro is public domain or MIT-0. The port's own licence is
not chosen yet.
