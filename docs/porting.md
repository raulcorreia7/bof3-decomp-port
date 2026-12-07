# Porting

Two jobs: bringing the port up on a new platform, and finding where the port and the PS1 part ways.

## Bringing up a new platform

The port needs a 32-bit x86 process that can map memory at 0x80000000. On another OS with that, the
work is small and in a fixed order; each step has a check.

1. **Toolchain.** Add `cmake/<triple>.cmake` and a preset in `CMakePresets.json`. Check:
   `cmake --preset <name>` configures.
1. **`os`.** Write `src/os/memory_<os>.cpp`: `MapFixed` (memory at a fixed address, read and write)
   and `SetExecutable` (page protection). Check: `make test` maps RAM and installs thunks.
1. **`dev`.** Write `src/dev/fault_<os>.cpp`: the access-fault and breakpoint hook with the eight
   x86 registers and the pc. Check: the program-image tests that end a child process on a trap.
1. **Core and disc.** Nothing to do: they use only the C++ library. Check: `make test` passes.
1. **PsyZ and SDL3.** Build them for the target; SDL3 owns windows, input and audio. Check:
   `make slice` reaches the title and matches the reference.

What will not port this way: a platform with no 32-bit x86 processes (macOS since 10.15, arm64).
`docs/architecture.md` ("Later") has the measured options.

## The divergence workflow

The port is correct when it does what the PS1 does. When it does not, find the first function that
differs, then fix the cause where it lives.

1. **Reproduce.** `make soak DISC=GAME.cue` runs seeds of random input headless; a failure writes a
   report with the stack ([observe.md](observe.md)). `addr2line -f -i -e build/i686/bof3 ADDR` names
   the stack addresses.
1. **Narrow to a function.** `make diff DISC=GAME.cue FUNC=Name SEED=1 FRAMES=1200` runs one
   function natively and as retail MIPS from the same RAM and registers, and compares the results.
   Walk down the callees until the results differ.
1. **Classify the cause.**
   - the game's C relies on a PS1 behaviour the host lacks (a low read, an uninitialised local, a
     signedness detail): a port-side shim in `cmake/unit_fixes.toml`, or a decomp seam when the
     source would be cleaner;
   - an SDK name behaves differently in PsyZ: fix it in the `sdk` layer, and note it for PsyZ;
   - a port mechanism (thunks, CD timing, threads): fix it in its layer, with a test.
1. **Prove it.** The soak seed passes further; the new test fails before the fix and passes after.
   `make survey` lists what only the decomp can change (`build/survey/DECOMP-FIXES.md`), and
   `make hacks` rewrites the hack table in [status.md](status.md).

A worked case, the area-24 loop, is in [dev/handoff.md](dev/handoff.md).
