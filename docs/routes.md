# Routes and simulation cases

A route is a text file in `tests/routes/` that plays a game session: it presses buttons, waits for
things the game does, and checks the result. A case in `tests/sim/suite.toml` says what the route
proves and how it runs. Time is always VBlanks counted from the game executable starting.

```text
# tests/routes/new-game.txt: title screen, then New Game. Vanilla settings.
include boot-to-title              # shared prefix; waits for the title within 658 VBlanks

step "Title screen"                # headings appear in failures and reports
wait vblanks 250
shot title                         # named screenshot, taken now
wait vblanks 718
hold start for 12
wait vblanks 288
shot title_menu

step "Name entry"
wait image emi/etc/start/09        # waits on the game, not on a count
wait vblanks 58
hold cross for 12
press cross every 80 for 14968     # a tap every 80 VBlanks for 14968 VBlanks
expect no crash
```

## Statements

One per line. `#` starts a comment, blank lines are ignored, words are lower case.

| Statement                                         | Meaning                                                                                                                                    |
| ------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------ |
| `step "Name"`                                     | Heading. Failures name the step and the line.                                                                                              |
| `include ROUTE`                                   | Insert `tests/routes/ROUTE.txt` here (next to the including file).                                                                         |
| `require fast-cd-load`                            | A non-vanilla switch the route needs. Other values: none yet.                                                                              |
| `wait vblanks N`                                  | Let N VBlanks pass.                                                                                                                        |
| `wait image NAME [timeout N]`                     | Until program image NAME first installs. With `timeout` the route fails if later.                                                          |
| `wait display K [timeout N]`                      | Until the display turns on for the K-th time after two VBlanks off (2 follows the logo). `until` may follow `wait`.                        |
| `press B...` / `release B...` / `release all`     | Hold buttons until released. Names: `cross circle square triangle l1 l2 r1 r2 l3 r3 start select up down left right`.                      |
| `hold B... for N`                                 | Hold for N VBlanks, then release. Time passes.                                                                                             |
| `tap B...`                                        | `hold` for 8 VBlanks.                                                                                                                      |
| `press B... every P for N`                        | A tap every P (8 or more) VBlanks for N VBlanks.                                                                                           |
| `press B... every P until image NAME [timeout N]` | Tap every P VBlanks until NAME installs.                                                                                                   |
| `at T STATEMENT`                                  | Run STATEMENT at VBlank T. Recordings are only these lines.                                                                                |
| `shot NAME`                                       | Screenshot here, in the report under NAME. Must follow a `wait` that fixes the time.                                                       |
| `expect image NAME loaded`                        | The image installed at some point in the run.                                                                                              |
| `expect no crash`                                 | No fault, hang or sanitizer report. Every case checks this; the line states it.                                                            |
| `compare display to reference NAME min R`         | The display area at this point matches the reference renderer in at least R of pixels. `textures` compares the texture pages. Needs cargo. |
| `digest audio`                                    | Record the sound and check it against the case's `audio` thresholds.                                                                       |

Statements run in order and each starts where the last ended: a `wait` ends when its event happened,
a `hold` ends when it releases. Waits on an image start at the later of that moment and the image
install, so order waits as the game installs the images. A `shot` or `compare` after
`press ... until` has no fixed time: put a `wait` before it.

The game binary (`bof3 --input FILE`) reads the input statements. `tools/simulate.py` strips
`include`, `require`, `shot`, `expect`, `compare` and `digest` and passes the rest, one line per
source line, so a failure reports the route file and line.

## Recordings and replaying a crash bundle

A crash bundle's `input.txt` and `--record-input` files hold `at N hold B... for N` lines (or legacy
`MASK@FROM-UNTIL` lines, which `tools/simulate.py` converts automatically via
`tools/route_legacy.py`): exact VBlanks, no waits.

To **replay a crash bundle as a simulation** in one command (reads `input.txt`, applies
`fast_cd_load: true` and `vsync:` from `backtrace.txt`, and reports any fault, hang, sanitizer hit,
or snapshot-restore failure):

```sh
python3 tools/simulate.py route replay build/linux-x64/saves/crashes/crash-... \
    --disc GAME.cue [--snapshot]
```

Pass `--snapshot` to start from the bundle's `snapshot.bin` instead of booting from frame 0; omit it
to replay from boot.

To **turn a crash bundle into a permanent readable route**, replay it and anchor each press to the
image installed before it:

```sh
python3 tools/simulate.py route explain build/linux-x64/saves/crashes/crash-... \
    --disc GAME.cue [--fast-cd-load] > tests/routes/my-bug.txt
```

Edit the output (add `step` headings, `shot` and `expect` lines), add a case in
`tests/sim/suite.toml`, and run `python3 tools/simulate.py --case my-bug`. Legacy `MASK@FROM-UNTIL`
files can also be converted standalone with `python3 tools/route_legacy.py FILE`.

## Cases

```toml
[[cases]]
id = "frontier-new-game"
suite = "frontier"               # group for --suite
tier = "quick"                   # quick: every commit; long: minutes
description = "Title to name entry with real button presses: every screen draws and changes"
route = "new-game"               # tests/routes/new-game.txt
needs = ["disc"]                 # disc, tree (BOF3_TREE), snapshot, cargo; absent data skips
frames = 3100                    # run limit in VBlanks
expect = { shots_not_black = true, shots_progress = true, audio = { min_peak = 500, min_rms = 50.0 } }
```

`until_image` stops the run when that image installs. `permute` multiplies a case over settings. A
case without `route` uses `input = { policy = "random", seed = N }` or no input.

```sh
python3 tools/simulate.py --list                 # table: name, tier, runs, last result, description
python3 tools/simulate.py --suite all --tier quick
python3 tools/simulate.py --case frontier-new-game --watch
```

A failure prints the step, the route line, what was expected and what was seen, then the screenshot
folder and log. To add a test: write the route, add a case with a description, run it, and open the
shots before trusting a pass. Keep a case only when it guards a contract, a bug class that happened,
or a milestone; extend an existing route before adding a new one that fails for the same reason.
