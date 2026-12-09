# Observing a run

A run can be read without watching a window: a JSON report, PNGs, and the log under one folder. Run
`bof3 --help` for the full list of headless and capture flags (`--headless`, `--out`, `--frames`,
`--until`, `--seed`, `--input`, `--shot`, `--vram-dump`, `--audio-out`, `--digest-log`, `--report`).

```sh
bof3 --disc GAME.cue --headless --seed 7 --frames 6000 --shot 600,1200 --vram-dump
make soak DISC=GAME.cue            # seeds one after another; failures in build/observe/soak
```

An input script (`--input FILE`) is a list of `MASK@FROM-UNTIL` words (`#` starts a comment): the
hex PS1 pad bitmask (see `src/psx/pad_bits.h`) is held from frame `FROM` up to, not including,
`UNTIL`. Overlapping words combine. The same format drives the reference interpreter
(`tools/reference`), whose frames count from power-on.

Exit status: `0` reached, `2` timeout or hang (no frame for 20 s), `3` a call with no native body,
`4` a memory fault.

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

`addr2line -f -i -e build/linux-x64/bof3 ADDR…` names the `stack` addresses.
