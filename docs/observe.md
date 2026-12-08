# Observing a run

A run can be read without watching a window: a JSON report, PNGs and the log, under one folder.

```
bof3 --disc GAME.cue --headless --seed 7 --frames 6000 --shot 600,1200 --vram-dump
make soak DISC=GAME.cue            # seeds one after another; failures in build/observe/soak
```

| option               | effect                                                                                                                          |
| -------------------- | ------------------------------------------------------------------------------------------------------------------------------- |
| `--headless`         | no window and no sound device (SDL's offscreen and dummy drivers), 1x                                                           |
| `--out DIR`          | the run's folder; `build/observe/run` when headless                                                                             |
| `--frames N`         | end after N frames (exit 0), or the timeout for `--until` (exit 2)                                                              |
| `--until image:NAME` | end when that program image installs (`emi/etc/start/08`), exit 0                                                               |
| `--seed S`           | port 0 is a digital pad holding random buttons, from seed S                                                                     |
| `--input FILE`       | port 0 holds the buttons FILE schedules (below)                                                                                 |
| `--shot F,F…`        | `DIR/shot-F.png`: the display area at 1x after frame F                                                                          |
| `--vram-dump`        | `DIR/vram.png`: the whole VRAM when the run ends                                                                                |
| `--audio-out FILE`   | write the game's sound to a 44.1 kHz stereo WAV, one VSync of samples per frame                                                 |
| `--digest-log FILE`  | write per-VBlank 5-domain state digests (`ram`, `scratchpad`, `vram`, `spu_ram`, `audio_pcm`) for `tools/reference/lockstep.py` |
| `--report FILE`      | the JSON report; `DIR/report.json` when `--out` is given                                                                        |

An input script is a list of `MASK@FROM-UNTIL` words, `#` starting a comment: the hex pad mask (PS1
bit order: Select 0001, Start 0008, Up 0010, Right 0020, Down 0040, Left 0080, L2 0100, R2 0200, L1
0400, R1 0800, Triangle 1000, Circle 2000, Cross 4000, Square 8000) is held from frame FROM up to,
not including, UNTIL. The masks of overlapping words combine. The same words drive the reference
interpreter (`tools/reference`), whose frames count from power-on.

Exit status: 0 reached, 2 timeout or hang (no frame for 20 s), 3 a call with no native body, 4 a
memory fault.

## report.json (schema 1)

| key            | value                                                                                            |
| -------------- | ------------------------------------------------------------------------------------------------ |
| `schema`       | 1                                                                                                |
| `status`       | the exit status                                                                                  |
| `reason`       | one line: `frames reached`, `hang: no frame for 20 s`, the fault or unserved call                |
| `frames`       | frames run                                                                                       |
| `seed`         | the input seed, 0 for none                                                                       |
| `images`       | `{frame, image}` for each program image installed, in order                                      |
| `counts`       | `no_native`, `low_read_sites`                                                                    |
| `low_reads`    | `{function, host_pc, address, hits}` per instruction that read kernel RAM through a null pointer |
| `stubs`        | `{name, calls}` for each SDK stub hit                                                            |
| `frame_cpu_ms` | `p50`, `p99` of process CPU time per frame                                                       |
| `stack`        | on a hang: the game thread's pc, then code addresses found on its stack                          |
| `log_tail`     | the last 20 lines of the log                                                                     |
| `artifacts`    | `log`, `vram`, `shots`: paths                                                                    |

`addr2line -f -i -e build/linux-x64/src/game/bof3 ADDR…` names the `stack` addresses.
