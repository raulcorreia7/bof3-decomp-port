# Settings

`bof3.toml` holds every setting. Each key is optional, and the command line wins over the file. The
file is in the user's config folder, or beside `bof3-enhanced` when a `portable.txt` or a
`bof3.toml` is there; `--config PATH` names another file. `bof3-enhanced` rewrites it only for the
window size and a disc folder you pick, and keeps the other keys. `--vanilla` ignores the file and
runs the console without the port's additions: no cheats, fast-forward, rewind, intro fade or
suspend state, and memory cards kept in memory unless `BOF3_SAVE_DIR` names a folder. Switches given
after it still apply.

<!-- BEGIN GENERATED:settings -->

```toml
[disc]
path = ""  # The same, as a switch

[window]
width = 0  # Saved window width in pixels
height = 0  # Saved window height in pixels

[log]
level = "info"  # Log error, warn, info or debug and above (default: info; [log] level in the file)
channels = ""  # Per-channel log levels, e.g. cd=debug,spu=off ([log] channels in the file)

[video]
look_preset = "faithful"  # Curated visual preset (faithful, crisp, smooth, crt, modern_hd, or custom)
internal_res = 1  # Draw at N times the PS1 resolution (default: 1; 0 picks for the window)
aspect = "console"  # Viewport aspect ratio (console, display, integer, fill, or crop_16_9)
widescreen = "off"  # Render more geometry or automatically match the current display
fullscreen = false  # Borderless fullscreen window
metrics_hud_mode = 0  # Override metrics HUD layout (0=Off, 1=Horizontal, 2=Compact, 3=Graph, 4=Full)
filter = "nearest"  # Output presentation filter (nearest or bilinear)
present_shader = "nearest"  # Output scaling filter (sharp_bilinear, nearest, bilinear, bicubic, pixel_art_aa, lanczos, cas, or fsr1)
tex_3d_filter = "nearest"  # Texture sampling filter for 3D, sprites, and 2D (nearest, bilinear, sharp_bilinear, or pixel_art_aa)
texture_scale = "off"  # Upscale sprites and textures using the selected scaler (off, 2x, or 4x)
texture_scale_algo = "xbrz"  # Pixel-art texture scaling algorithm (xbrz, mmpx, scalefx, or hqx)
aa_mode = "off"  # Internal render target anti-aliasing (off, msaa_2x, msaa_4x, or ssaa_2x)
post_aa = "off"  # Anti-aliasing pass before scaling (off, fxaa, or smaa); combines freely with the display effect
display_effect = "off"  # Display-side effect after scaling (off, crt, crt_heavy, ntsc, lcd, ntsc_crt, or ntsc_crt_heavy)
texture_policy = "all"  # Which textures the 3D texture filter applies to (all, polys_only, or sprites_only)
dither = "auto"  # PS1 15-bit dithering mode (auto, off, on, or deband)
color_24bit = false  # 24-bit color output instead of 15-bit PS1 RGB555
chroma_smooth = false  # Smooth 24-bit MDEC movie chroma blocks while preserving luminance detail
flash_reduction = false  # Soften full-screen white flashes
vsync = "off"  # Vertical sync mode
hud_opacity = 60  # HUD background opacity percent
hud_corner = "top_left"  # Corner for the performance HUD
show_fps = false  # Legacy flag selecting the simple HUD when metrics_hud_mode is 0
debug_vram = false  # Show the full 1024x512 PS1 VRAM

[gameplay]
input_display = false  # On-screen controller input overlay
fast_forward_speed = 4  # Fast-forward speed multiplier (2, 3, 4, 8, 16, 32, or 0 for uncapped)
fast_forward_mode = "hold"  # Fast-forward activation mode (hold or toggle)
mute_fast_forward = false  # Silence audio while fast-forwarding
rewind_enabled = false  # Record periodic snapshots for live rewind
suspend_on_quit = false  # Save a suspend state on exit and resume on next launch
crash_backup_minutes = 0  # Rolling crash-recovery backup interval in minutes (0 disables, default 0)
fast_cd_load = false  # Accelerate non-streaming CD loads within the game's sector buffer limit ([gameplay] fast_cd_load)
message_speed = "1"  # Dialogue reveal speed (1x uses the in-game setting, 2x, 4x, or instant)
intro_fade = false  # Smoothly fade in the first frame on launch
battle_fast_forward = false  # Speed up simulation automatically while in battle
skip_logo = false  # Skip the startup publisher logo movie
auto_save_area = false  # Automatically write an auto-save state when entering a new area
developer_mode = false  # Reveal the Developer tab and enable the debug console
glyph_style = "auto"  # Controller button icon style
turbo_confirm = false  # Rapid-fire confirm button while held

[audio]
volume = 1.0  # Master output volume
music_volume = 1.0  # Music (BGM / XA) volume
sfx_volume = 1.0  # Sound effects volume
muted = false  # Silence all audio output
latency = "balanced"  # Audio output buffer latency target
low_pass = false  # Gentle analog-style low-pass filter on audio output
device = ""  # Audio playback device name (empty uses system default)
mute_output = false  # Mute system audio output while still running the SPU mixer and --audio-out ([audio] mute_output)
mute_on_focus_loss = false  # Mute audio when the window loses focus
pause_on_focus_loss = false  # Pause simulation when the window loses focus

[cheats]
no_random_encounters = false  # Disable random battles on the field and world map
exp_multiplier = 1  # Battle experience point multiplier
zenny_multiplier = 1  # Battle zenny reward multiplier
drop_rate_multiplier = 1  # Battle item drop rate multiplier

[saves]
card1 = "card1.mcr"  # Memory card image file name for Slot 1
card2 = "card2.mcr"  # Memory card image file name for Slot 2

[radial]
slot_1 = "save"  # Command assigned to radial menu wedge 1 (North)
slot_2 = "load"  # Command assigned to radial menu wedge 2 (North-East)
slot_3 = "rewind"  # Command assigned to radial menu wedge 3 (South-East)
slot_4 = "fast_forward"  # Command assigned to radial menu wedge 4 (South)
slot_5 = "fast_story"  # Command assigned to radial menu wedge 5 (South-West)
slot_6 = "menu"  # Command assigned to radial menu wedge 6 (North-West)
```

<!-- END GENERATED:settings -->

```toml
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

Run `bof3 --help` for the full CLI flag reference (disc path, config override, `--doctor`, video/log
flags, and headless options; see also [observe.md](observe.md)).

Save card CLI:

```sh
bof3-enhanced --save-export <card.mcr> <out.toml> [--slot N] [--format toml|json]
bof3-enhanced --save-import <card.mcr> <in.toml> [--slot N] [--format toml|json]
```

## First run

With no disc beside `bof3-enhanced`, in `[disc] path` or on the command line, a window says "Drop
your Breath of Fire III disc here, or press Enter to browse". Drop a `.cue` image or the folder of
extracted files, press Enter to pick an image, or F to pick a folder. A disc that is not the
supported release (serial `SLUS-00422`) gets a sentence naming the serial found; the window stays
open for another try. The accepted choice is written to `[disc] path`. Esc or closing the window
quits. Runs without a window never open it and log the problem instead.

## The log

`bof3-enhanced` prints one line per event to the terminal and to `bof3.log` in the user folder; the
last run is kept as `bof3.previous.log`. A line is the time, the level, the area and one sentence:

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

### Display and widescreen

Enhanced can expand the game viewport independently of the output and internal resolution. Select
`video.widescreen = "auto"` to match the current drawable aspect, limited to 120 extra columns
per side. Automatic and fixed modes respect the window safe area when available. Resize, monitor
and fullscreen changes are applied after the current frame. The fixed aspect choices preserve their
extent across displays. Off retains the original rendering bounds.

For automatic render resolution, select `video.internal_res = 0`. The existing automatic scale
cap remains in effect; widescreen also accounts for drawable width when selecting a scale.
Original and Classic builds retain retail game rendering. Actual console and mobile support
requires a suitable platform backend; automatic sizing does not imply that one exists.
