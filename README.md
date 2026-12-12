# Breath of Fire III

A standalone native port of *Breath of Fire III* (NTSC-U, `SLUS-00422`). No game data or copyrighted
disc files are included.

## Quick start

1. Supply your own copy of *Breath of Fire III* (USA): a `.cue`/`.bin` image, an `.iso`, or a folder
   of extracted disc files.
1. Put the disc image or folder beside `bof3-enhanced`, or start `bof3-enhanced` and pick or drop
   the disc in the opening prompt. You can also pass a disc on the command line:

```sh
bof3-enhanced "/path/to/Breath of Fire III (USA).cue"
```

Once accepted, your disc path is saved in `bof3.toml` so plain `bof3-enhanced` boots directly next
time.

## Files and saves

- **Settings**: `bof3.toml` in your user config folder, or beside `bof3-enhanced` if `portable.txt`
  or `bof3.toml` is next to the executable (see [docs/settings.md](docs/settings.md)).
- **Saves and states**: memory cards and save states live under `saves/` in that same folder (or set
  `BOF3_SAVE_DIR`).
- **Logs**: `bof3.log` is written beside `bof3-enhanced` (rotating previous run to
  `bof3.previous.log`).

## Common commands

```sh
bof3-enhanced --help                         # Player options
bof3-enhanced --help-all                     # All options (including debugging tools)
bof3-enhanced --version                      # Print version and build info
bof3-enhanced --doctor                       # Check environment, GPU/audio drivers, and disc discovery
bof3-enhanced --set gameplay.skip_logo=true  # Override any setting for one run
bof3-enhanced --fullscreen                   # Start fullscreen (--windowed for window)
bof3-enhanced --log-channel cd=debug,spu=off # Filter log channels (--log-level controls overall level)
bof3-enhanced --save-export card1.mcr slot1.toml --slot 1 --format toml
bof3-enhanced --save-import card1.mcr slot1.toml --slot 1
bof3-enhanced --vanilla                      # Play without cheats, fast-forward, rewind, or autosaves
```

## Documentation

- [Settings & controls](docs/settings.md)
- [Building from source](docs/building.md)
- [Architecture](docs/architecture.md)
- [RetroAchievements integration design](docs/retroachievements.md)
- [Changelog](CHANGELOG.md)
- [Releasing](docs/releasing.md)
- [Third-party notices](NOTICE)
