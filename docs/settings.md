# Settings

`bof3.toml` holds every setting. Each key is optional, and the command line wins over the file. The
file is in the user's config folder, or beside `bof3` when a `portable.txt` or a `bof3.toml` is
there; `--config PATH` names another file. `bof3` rewrites it only for the window size and a disc
folder you pick, and keeps the other keys.

```toml
[disc]
path = "/path/to/Breath of Fire III (USA).cue"   # a .cue or a folder

[video]
internal_res = 0        # 0 = auto, 1 = native PS1, 2..8 = a multiple (--internal-res N)
fullscreen = false      # true = borderless fullscreen (F11 / Alt+Enter)
aspect = "display"      # display (4:3), native, or fill
filter = "nearest"      # nearest or bilinear
tex_3d_filter = "nearest" # nearest, bilinear, or sharp_bilinear
dither = "auto"         # auto, off, or on
color_24bit = false     # true = 24-bit color output instead of 15-bit PS1 RGB555
post_shader = "off"     # off, scanlines, crt, or lcd
flash_reduction = false # soften full-screen white flashes
vsync = "auto"          # auto, off, or on
metrics_hud_mode = 0    # 0 = off, 1 = compact, 2 = frametime graph, 3 = full systems (F8)
show_fps = false        # compact top-right performance HUD pill
debug_vram = false      # show the full 1024x512 PS1 VRAM

[audio]
volume = 1.0            # 0.0..1.0 master output volume
music_volume = 1.0      # 0.0..1.0 music (BGM / XA) volume
sfx_volume = 1.0        # 0.0..1.0 sound effects volume
latency = "balanced"    # low (25 ms), balanced (35 ms), or safe (50 ms)
muted = false           # silence all audio output
mute_on_focus_loss = true
pause_on_focus_loss = false

[gameplay]
fast_forward_speed = 4  # 2, 3, 4, 8, or 0 (uncapped)
fast_forward_mode = "hold" # hold or toggle
mute_fast_forward = true
rewind_enabled = true
rewind_buffer_mb = 64   # 32, 64, or 128
glyph_style = "auto"    # auto, playstation, xbox, or switch (PromptFont glyphs)
turbo_confirm = false   # rapid-fire confirm button while held
input_display = false   # on-screen controller input overlay
suspend_on_quit = false # save a suspend state on exit and resume on next launch
fast_cd_load = false    # opt-in faster non-streaming CD loads (up to 22 sectors/frame)

[window]                # written by bof3 when the window is resized
width = 960
height = 720            # unset: a 4:3 size that fits the monitor

[log]
level = "info"          # error, warn, info or debug (--log-level, -v, -q)

[input]                 # Comfort settings; reloaded while the game runs
left_deadzone = 0.25    # 0.0..0.95; left stick dead zone
left_diagonal = 0.35    # 0.0..0.95; off-axis threshold for diagonals
right_deadzone = 0.35   # 0.0..0.95; right stick dead zone for L1/R1 camera turn
trigger_threshold = 0.25 # 0.05..0.95; analog trigger threshold for L2/R2

[input.keys]            # SDL key names or chords ("Ctrl+R"); a list binds several keys
cross = ["Z", "Space"]

[input.pad]             # SDL gamepad names or chords ("back+start"); a list binds several
cross = "south"
```

## Controls

A keyboard or any SDL gamepad drives pad 0. Gamepads can be connected, removed and reconnected at
any time without restarting. Everything is rebindable under `[input.keys]` and `[input.pad]`; keys
not listed keep their default.

The left stick maps to the game's 8 directions (using `left_deadzone` and `left_diagonal`), the
right stick turns the camera (`l1`/`r1`, using `right_deadzone`), and the triggers act as `l2`/`r2`
(using `trigger_threshold`). All stick and trigger settings are Comfort settings and do not change
how the game runs. The original game uses a digital pad only (`PadInit(0)`) and never drives
vibration, so there is no vibration setting.

Chords use `+` (for example `back+start` or `left_stick+right_stick`). The `Guide` button is left
unbound by default so it never clashes with Steam or OS overlays, `left_stick+right_stick` opens the
menu without passing L3/R3 to the game, `back+start` opens help without passing Select/Start, and
holding `right_stick` (`radial`) hides R3 and right-stick camera turns from the game.

<!-- BEGIN GENERATED:controls -->

| action             | keyboard        | gamepad                           |
| ------------------ | --------------- | --------------------------------- |
| up                 | Up              | dpad_up, left_stick_up            |
| down               | Down            | dpad_down, left_stick_down        |
| left               | Left            | dpad_left, left_stick_left        |
| right              | Right           | dpad_right, left_stick_right      |
| cross              | Z               | south                             |
| circle             | X               | east                              |
| square             | A               | west                              |
| triangle           | S               | north                             |
| l1                 | Q               | left_shoulder, right_stick_left   |
| r1                 | W               | right_shoulder, right_stick_right |
| l2                 | 1               | left_trigger                      |
| r2                 | 2               | right_trigger                     |
| l3                 | 3               | left_stick                        |
| r3                 | 4               | right_stick                       |
| start              | Return          | start                             |
| select             | Backspace       | back                              |
| menu               | Escape          | left_stick+right_stick            |
| help               | F1              | back+start                        |
| radial             | G               | right_stick                       |
| fast_forward       | Tab             | (none)                            |
| quick_save         | F5              | (none)                            |
| quick_load         | F7              | (none)                            |
| prev_slot          | F2              | (none)                            |
| next_slot          | F3              | (none)                            |
| rewind             | F4              | (none)                            |
| fullscreen         | F11, Alt+Return | (none)                            |
| screenshot         | F12             | (none)                            |
| pause              | P               | (none)                            |
| soft_reset         | Ctrl+R          | (none)                            |
| fast_forward_cycle | Shift+Tab       | (none)                            |
| metrics_hud        | F8              | (none)                            |

<!-- END GENERATED:controls -->

## Command line

| option             | effect                                                                |
| ------------------ | --------------------------------------------------------------------- |
| `FILE.cue`         | the disc image (the same as `--disc`)                                 |
| `--disc PATH`      | a `.cue` image or an extracted folder                                 |
| `--mods PATH`      | loose-file override directory (`OverrideDisc`)                        |
| `--config PATH`    | another settings file                                                 |
| `--doctor`         | check disc, mods, saves, audio, and video setup and exit              |
| `--internal-res N` | the `[video] internal_res` value; a VRAM dump and headless runs use 1 |
| `--fast-cd-load`   | accelerate non-streaming CD loads (`[gameplay] fast_cd_load`)         |
| `--log-level L`    | the `[log] level` value: error, warn, info (default), or debug        |
| `-v`, `--verbose`  | one log level more; `-q`, `--quiet` one less (repeat to step again)   |
| `--log-file PATH`  | write the log here instead of `bof3.log` in the user folder           |
| `--list-missing`   | print the game functions with no native body                          |
| `--load-only`      | stop after loading the executable                                     |

Save card CLI:

```sh
bof3 save export <card.mcr> <out.toml> [--slot N] [--format toml|json]
bof3 save import <card.mcr> <in.toml> [--slot N] [--format toml|json]
```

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

Memory cards are stored as raw PlayStation `.mcr` files (`card1.mcr` and `card2.mcr`) in the saves
folder. Save states (`slot_1.b3s` through `slot_10.b3s`) are stored separately under `states/`, and
PNG screenshots (`F12`) under `screenshots/`. Press `Escape`, `Guide`, or `L3+R3` in-game to open
the overlay for save states, video, audio, live control rebinding, performance telemetry and system
actions.
