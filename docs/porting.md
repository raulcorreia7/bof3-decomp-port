# Porting

Two jobs: bringing the port up on a new platform, and finding where the port and the PS1 part ways.

## Bringing up a new platform

The port needs a 32-bit x86 process that can map memory at 0x80000000. On another OS with that, the
work is small and in a fixed order; each step has a check.

1. **Toolchain.** Add `cross/<triple>.ini`. Check:
   `meson setup build/<name> --cross-file cross/<triple>.ini` configures.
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

The port is correct when it does what the PS1 does, frame by frame. When it does not, find the first
function that differs, then fix the cause where it lives.

1. **Reproduce.** A route (an input script) that reaches the symptom from boot. Run it under
   lockstep: psx-machine and the port on the same input, RAM compared at each VSync. The first
   divergence is reported as a frame, an address and the symbol that owns the address.
1. **Narrow to a function.** The divergence's address names a global; the functions that write it in
   that frame are the suspects. The per-function differential test runs one suspect natively and
   through the bridge interpreter from the same RAM and registers, and compares the results.
1. **Classify the cause.**
   - the game's C relies on a PS1 behaviour the host lacks (a low read, an uninitialised local, a
     signedness detail): a port-side shim, or a decomp seam when the source would be cleaner;
   - an SDK name behaves differently in PsyZ: fix it in the `sdk` layer, and note it for PsyZ;
   - a port mechanism (thunks, CD timing, threads): fix it in its layer, with a test.
1. **Prove it.** The route passes further under lockstep; the new test fails before the fix and
   passes after.

### Example: the attract-scene crash

With no input, the game leaves the title for its attract scene and faults in
`Area_FindOverlappingActor` (`area_scene_record.c:65`) at an address no table should hold, after
`Area_DrawGridActors` read through a pointer of 0x32. The low read is a symptom: something earlier
left a record with a small integer where a pointer belongs. The workflow:

1. Route: boot, wait at the title, let the attract scene start. Lockstep reports the first frame
   where the actor records differ from psx-machine's, and which record.
1. The functions that wrote that record in that frame are run natively and through the bridge from
   the same state; the one whose results differ is the cause.
1. Its fix goes to the layer that owns the cause, with a test, and the route moves on to the next
   divergence.
