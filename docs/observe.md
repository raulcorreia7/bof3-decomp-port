# Observing a run

A run can be read without watching a window: a JSON report, PNGs, and the log under one folder. Run
`bof3 --help` for the full list of headless and capture flags (`--headless`, `--out`, `--frames`,
`--until`, `--seed`, `--input`, `--shot`, `--vram-dump`, `--audio-out`, `--digest-log`, `--report`).

Every count is a VBlank since the game executable starts: `--frames`, `--shot`, `--dump-vram`, input
scripts, `--digest-log` rows and the report. `--shot` and `--dump-vram` also take anchors:
`image:NAME+N` is N VBlanks after the program image NAME first installs, and `display:K+N` is N
VBlanks after the K-th time the display turns on after two VBlanks off (`display:2` is the first
after the logo movie, on the port and on the PS1). `--vanilla` turns off everything the port adds to
the console (settings file, cheats, fast-forward, rewind, intro fade, suspend states, saved memory
cards); switches after it still apply. Kernel time follows the VBlank count, so two runs with the
same input give the same digests.

```sh
bof3 --disc GAME.cue --vanilla --headless --seed 7 --frames 6000 --shot 600,image:emi/etc/game/01+250
make soak DISC=GAME.cue            # seeds one after another; failures in build/observe/soak
```

An input script (`--input FILE`) is a list of `MASK@FROM-UNTIL` words (`#` starts a comment): the
hex PS1 pad bitmask (see `src/psx/pad_bits.h`) is held from VBlank `FROM` up to, not including,
`UNTIL`. `MASK@image:NAME+FROM-UNTIL` counts from the VBlank NAME first installed, so the press
follows the game when loads take longer. Overlapping words combine. Absolute words also drive the
reference interpreter (`tools/reference`), whose VBlanks count from power-on;
`tools/reference/lockstep.py` aligns the two on `display:2`.

Exit status: `0` reached, `2` timeout or hang (no frame for 20 s), `3` a call with no native body,
`4` a memory fault.

## report.json (schema 1)

| key          | value                                                                                            |
| ------------ | ------------------------------------------------------------------------------------------------ |
| `schema`     | 1                                                                                                |
| `status`     | the exit status                                                                                  |
| `reason`     | one line: `frames reached`, `hang: no frame for 20 s`, the fault or unserved call                |
| `vblanks`    | VBlanks run                                                                                      |
| `seed`       | the input seed, 0 for none                                                                       |
| `images`     | `{vblank, image}` for each program image installed, in order                                     |
| `display_on` | VBlanks where the display turned on after two VBlanks off (`display:K` anchors)                  |
| `counts`     | `no_native`, `low_read_sites`                                                                    |
| `low_reads`  | `{function, host_pc, address, hits}` per instruction that read kernel RAM through a null pointer |
| `stubs`      | `{name, calls}` for each SDK stub hit                                                            |
| `frametime`  | `wall_ms_per_presented_frame`, `sim_ms_per_vblank` (`p50`, `p99`), `vblanks_per_tick` histogram  |
| `stack`      | on a hang: the game thread's pc, then code addresses found on its stack                          |
| `log_tail`   | the last 20 lines of the log                                                                     |
| `artifacts`  | `log`, `vram`: paths; `shots`: `{at, vblank, path}`                                              |

`addr2line -f -i -e build/linux-x64/bof3 ADDR…` names the `stack` addresses.
