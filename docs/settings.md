# Settings

`bof3.toml` holds every setting. Each key is optional, and the command line wins over the file. The
file is in the user's config folder, or beside `bof3` when a `portable.txt` or a `bof3.toml` is
there; `--config PATH` names another file. `bof3` rewrites it only for the window size and a disc
folder you pick, and keeps the other keys.

```toml
[disc]
path = "/path/to/Breath of Fire III (USA).cue"   # a .cue or a folder

[video]
internal_res = 0        # 0 = auto, 1 = native PS1, 2.. = a multiple (--internal-res N)

[window]                # written by bof3 when the window is resized
width = 960
height = 720            # unset: a 4:3 size that fits the monitor

[log]
level = "info"          # error, warn, info or debug (--log-level, -v, -q)

[input.keys]            # SDL key names; a list binds several keys; reloaded while the game runs
cross = ["X", "Space"]
```

## Controls

A key or a gamepad drives pad 0. Keys not listed in `[input.keys]` keep their default.

| button | key   | gamepad        | button   | key       | gamepad           |
| ------ | ----- | -------------- | -------- | --------- | ----------------- |
| up     | Up    | d-pad up       | cross    | X         | south             |
| down   | Down  | d-pad down     | circle   | D         | east              |
| left   | Left  | d-pad left     | square   | Z         | west              |
| right  | Right | d-pad right    | triangle | S         | north             |
| l1     | Q     | left shoulder  | start    | Return    | start             |
| r1     | R     | right shoulder | select   | Backspace | back              |
| l2     | W     | left trigger   | l3       | 1         | left stick press  |
| r2     | E     | right trigger  | r3       | 2         | right stick press |

## Command line

| option             | effect                                                                |
| ------------------ | --------------------------------------------------------------------- |
| `FILE.cue`         | the disc image (the same as `--disc`)                                 |
| `--disc PATH`      | a `.cue` or a folder                                                  |
| `--config PATH`    | another settings file                                                 |
| `--internal-res N` | the `[video] internal_res` value; a VRAM dump and headless runs use 1 |
| `--log-level L`    | the `[log] level` value: error, warn, info (default) or debug         |
| `-v`, `--verbose`  | one log level more; `-q`, `--quiet` one less (repeat to step again)   |
| `--log-file PATH`  | write the log here instead of `bof3.log` in the user folder           |
| `--list-missing`   | print the game functions with no native body                          |
| `--load-only`      | stop after loading the executable                                     |

The options for runs without a window (`--headless`, `--seed`, `--frames`, `--shot` and the rest)
are in [observe.md](observe.md).

## First run

With no disc beside `bof3`, in `[disc] path` or on the command line, a window says "Drop your Breath
of Fire III disc here, or press Enter to browse". Drop a `.cue` image or the folder of extracted
files, press Enter to pick an image, or F to pick a folder. A disc that is not the supported release
(serial `SLUS-00422`) gets a sentence naming the serial found; the window stays open for another
try. The accepted choice is written to `[disc] path`. Esc or closing the window quits. Runs without
a window never open it and log the problem instead.

## The log

`bof3` prints one line per event to the terminal and to `bof3.log` in the user folder; the last run
is kept as `bof3.previous.log`. A line is the time, the level, the area and one sentence:

```
12:04:07.312  WARN  audio   device lost, reopening "Speakers"
```

Info lines are the milestones of a start (disc, video, ready); Debug is everything else. Colour is
used only on a terminal and `NO_COLOR` turns it off. A repeating event is logged once, then as
`last message repeated N times`. SDL's and PsyZ's messages go to the same log. Runs without a window
(`--headless`, `--seed`, `--input`, `--dump-vram`) write no file unless `--log-file` is given.

## Saves and the overlay

Not in the port yet. The plan is memory cards as `.mcr` files that emulators read, and an in-game
overlay for these settings ([architecture](architecture.md#settings-and-saves),
[status](status.md)). This page lists only what the code reads today.
