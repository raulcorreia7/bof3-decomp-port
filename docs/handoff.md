# Handoff

State on 2026-12-07 on `main` after the PR #1 integration, built against decomp `182b2c9`.
`docs/status.md` holds the full numbers and the hack table; this page is how to pick the work up.

## State in numbers

| number                                                    | value                                                            |
| --------------------------------------------------------- | ---------------------------------------------------------------- |
| game functions with no native body                        | 0 of 12,352 (112 SDK copies in the skipped logo aside)           |
| soak (random input, 6000 frames)                          | seeds 1001-1004 pass (12-07, after the battle/15 entry fix)      |
| furthest point reached                                    | first field map (Dauna Mine, area 24), random input              |
| frames in lockstep                                        | 0                                                                |
| units built through a shim / port patches / dropped units | 15 / 0 / 0                                                       |
| shims by kind                                             | declare 11, hide 9, includes 9, hide_in 1, 1 hand-written header |
| units built with `-fno-tree-dse -fno-dse`                 | 49 (`src/game/inside_object_units.txt`; was the whole game)         |
| stubs hit on the route                                    | `Exec` (logo skipped), `SsSepSetDecrescendo`                     |
| hazard sites (`tools/survey.py hazards`)                  | array bounds 327, return-type 86, cast-function-type 157         |

## Build, run, soak, diff

The decomp checkout is the workspace member `/home/rcorreia/projects/bof3/decomp` (the default
`BOF3_DECOMP_DIR`, `../bof3/decomp`). Other lanes move it; rebuild its ELFs before configuring.

```
cd /home/rcorreia/projects/bof3/decomp && make build JOBS=16      # refresh build/meson ELFs
cd /home/rcorreia/projects/bof3-decomp-port
make doctor                                                       # flags stale decomp ELFs
cmake --preset linux-x86 -DBOF3_DECOMP_DIR=/home/rcorreia/projects/bof3/decomp
ninja -j16 -C build/meson
python3 tools/shim_units.py --build build/meson                     # when units drop

export BOF3_DISC="/home/rcorreia/projects/bof3/decomp/inputs/external/Breath of Fire III (USA).cue"
export BOF3_TREE=/home/rcorreia/projects/bof3/decomp/build/disc
make check                                                        # format, build, lint, test, shims, slice
build/meson/bof3 --disc "$BOF3_DISC" --headless --out build/observe/run --seed 1001 \
    --frames 6000 --shot 1500,3000                                # report.json, log, PNGs
make soak DISC="$BOF3_DISC"                                       # failures: build/observe/soak/failures.tsv
make diff DISC="$BOF3_DISC" FUNC=Area_RunSetupIfNot SEED=1001 FRAMES=1200
```

`docs/observe.md` documents the options, exit codes (0 reached, 2 timeout or hang, 3 unserved, 4
fault) and the report schema.

## Divergence workflow: the area-24 case

1. Soak: every seed stopped with exit 2. The report's `stack`, put through
   `addr2line -f -i -e build/meson/bof3`, showed `Area_RunSetupChainBody` looping under
   `Game_EnterArea(24)`.
1. `make diff FUNC=Area_RunSetupStream SEED=1001`: retail MIPS returned and native code did not, so
   the fault lies below that call.
1. Going down the callees (`Area_RunSetupChainBody`, `Area_RunSetupRecord`, `Area_RunSetupIfNot`):
   `Area_RunSetupIfNot` returned 0x801F4579 natively and 0x801F457A on the PS1.
1. Cause: a `void` function called through a `u8* (*)(u8*)` cast. The PS1's v0 kept the cursor, but
   natively eax did not.
1. Fix: `patches/0002`, listed for the decomp in `DECOMP-FIXES.md` (`tools/survey.py fixes`).
   `tools/survey.py hazards` lists the class (return-type, cast-function-type).

## Mechanisms a newcomer would not guess

- **Patched copies:** `patches/*.patch` are applied at configure time to copies under
  `build/meson/gen/patched`. A patched header shadows the decomp's for every unit (the patched tree
  leads each unit's include path). A patch that no longer applies stops the configure.
- **Shim generator:** `tools/shim_units.py` writes `src/game/unit_fixes.toml` from compiler errors.
  `gen_image.py` probes each unit and applies an entry only when the unit fails without it.
- **Static aliases:** a static function that a retail table points at gets a global
  `bof3_static_<ADDR>` alias, through a generated forced include (`tools/resident_statics.py`).
- **Install on the EMI hook:** `PORT_EMI_ARCHIVE_LOADED()` calls `Port_EmiArchiveLoaded`, which runs
  `OverlayRegistry::Refresh`. The late-install fault fallback stays as a counter (`fallback_hits`)
  until lockstep routes show it never fires.
- **Watchdog:** with `--out` or `--headless`, 20 s without a frame samples the game thread (pc and
  code words on its stack) and exits 2.
- **Retail-code shadow:** `WriteHook` keeps the bytes it replaces; `--diff` snapshots put them back.

## Known traps

- Stale decomp ELFs: symbols go missing or `--list-missing` jumps (for example 171). Run
  `make build` in the decomp, then reconfigure.
- The decomp moves under you: units drop after renames. Run `shim_units.py`, then check
  `gen_image`'s "0 dropped".
- `--diff` counts no nested calls while a capture is armed; the Nth call means the Nth outermost
  one. Arguments that point to the host stack (`&cursor`) cannot be replayed in MIPS.
- GTE state is not in the snapshot, so a function that uses the GTE needs that state seeded first.
- zsh `noclobber`: redirect with `>|`.
- SDL ignores SIGTERM in a busy game; `timeout -s KILL` is what stops a hung run.

## Two lanes (owner, 2026-12-07)

After PR #1, the port work splits. **Correctness lane:** the three silent bugs; the EMI loader
without code blobs (`/home/rcorreia/.cache/bof3-swarm/briefs/port-emi-loader.md`: activate each
overlay by destination and first word through a wrapper at `EMI_LoadToRam`, never copy code bytes,
install the executable from its function list, delete hashing, the Refresh scan, the late fallback
and the prelude hook; a "strip test" disc with code bytes zeroed must render the same; reset overlay
statics on activation); then the route under lockstep to the credits. Game-code changes are a
reviewable diff against the pinned decomp, each marked BACKPORT (written to `DECOMP-FIXES.md`) or
PORT-ONLY with one line of why; both counts go in `status.md`. **Platform lane:** everything in the
next section.

## Correctness lane: state and next step

Landed (PR #3): static data at PS1 addresses (overlay host statics 357 → 6 const switch tables), low
reads served for one instruction with the register restored (seed 1001 shows 12 sites, all null
pointers into kernel RAM), the decomp's SDK members left to PsyZ (renames 42 → 37). The fault
handler stays installed in release for the low reads alone: the host cannot map the first 64 KB and
the read value matters (`Area_DrawGridActors` sorts on it); everything else in it is a diagnostic. A
KUSEG mirror above 64 KB is deferred: 0 sites there on any run so far.

Next, the loader (`port-emi-loader.md`), as worked out:

1. **Table.** `prefix_image.py` adds to each image's JSON its destination (lowest allocated section
   address), the first word at it (from the ELF bytes) and its code range (functions are one
   contiguous range). `gen_dispatch.py` emits them beside the function lists.
1. **Wrapper.** The executable's install puts a port function at `EMI_LoadToRam`'s PS1 address
   instead of the native body. It reads `g_EmiStep` (0 on an entry's first sector), `g_EmiLoadArg`
   (destination) and `g_EmiBytesLeft`; on the first sector it forgets every installed image
   overlapping `[dest, dest + size)` and picks the image by (dest, first word); it calls the native
   `EMI_LoadToRam`; when `g_EmiBytesLeft` reaches 0 it activates the image (thunks and trap fill, no
   hash).
1. **No code bytes.** The sdk CD layer owns `CdGetSector`: while the wrapper names a program entry,
   bytes falling in its code range go to the retail shadow (`call_hooks.cpp`, the difftest reads it)
   instead of RAM, and the first word is read from the sector before anything is skipped. Then
   delete FNV hashing, `RetailBytesInRam`/`CodeInRam`/`HooksIntact`, `Refresh` and its VSync call,
   the late-install fallback in `call_redirect.cpp`, `Port_EmiArchiveLoaded` and the prelude macro;
   tell the coordinator so the decomp drops `PORT_EMI_ARCHIVE_LOADED`.
1. **Strip test.** A dev script copies the extracted disc folder, zeroes the code bytes of every
   program entry (code ranges from the table, entries from `config/disc.toml` and the EMI TOCs),
   runs `--dump-vram` on both and compares; a CI job runs it where a disc is available.

Unverified: the COFF path of `tools/static_data.py` and the Windows single-step path (CI builds no
game; a MinGW game build under wine is the check).

Divergence suspects from the PsyZ overlap check (`briefs/port-psyz-overlap.md`), port-side fixes
only: our `DrawOTag` feeds PsyZ word by word and PsyZ drops words once its 0x4000-word queue is full
(measure the peak per frame, split or flush first); PsyZ's `ClearImage` runs at once while our
queued words wait; our `SetDefDrawEnv` sets dfe 0 (PsyQ: h \<= 256 on NTSC); `MulMatrix2` and
`ApplyMatrixSV` lack IR saturation and FLAG (go through PsyZ's MVMVA); GTE OFX/OFY fractions are
dropped.

Then the route (`--input` scripts, `make diff` per divergence). Research items from the coordinator
for the route: a UBSan/ASan build of the game over the soak first, the pointer-width audit, exact
record/replay, the frame clock (VSync(-1), 30/60 logic ticks), GTE RTPS/RTPT bit-exact.

## Platform lane handoff

- **Build today:** CMake (`CMakeLists.txt` for the port layers and tests, `cmake/game.cmake` for the
  game, `cmake/i686-*.cmake` toolchains, presets `linux-x86` and `windows-x86`). Configure runs
  `tools/gen_image.py` (unit probe, per-unit shims from `src/game/unit_fixes.toml`, the DSE unit list
  `src/game/inside_object_units.txt`, resident link script, statics aliases); each overlay is an object
  library namespaced by `tools/prefix_image.py`. A configure takes about 5 s; a full game build at
  `-j6` a few minutes.
- **Platform code:** `src/os` (fixed-address memory, POSIX and Windows), `src/core` (address space,
  EXE loader, image registry, options and `bof3.toml`, key bindings), `src/disc` (CUE and folder
  back ends, SHA-1 identity), `src/sdk` (PsyZ glue, GPU bridge, CD, kernel, missing SDK entries),
  `src/app` (main, observe, diff capture, disc picker, window state, input state), `src/dev` (call
  redirect, difftest, fault handlers). Tests in `tests/`.
- **Decisions already taken:** one settings file `bof3.toml` with tables `[disc]`, `[video]`,
  `[window]`, `[input.keys]` (more to come: `[audio]`, `[input.pad]`, `[saves]`); a saved value
  keeps every other table; no JSON. Headless, soak and VRAM-dump runs never open the audio device,
  never read key bindings and never resize the window. Audio opens at start (`Psyz_AudioInit`).
  Windows is MinGW-w64 i686, static, CI cross-builds it and runs the map test under wine. Owner asks
  on top: Meson with fast builds, module merge and review, architecture-neutral build
  (machine-specific code only in memory, thunk encoding and fault decoder; CI compile-only on x86-64
  and aarch64), settings overlay and input UI, audio quality, rendering options and filters, drop-in
  test, bench, CI matrix; and engine statistics and debug commands: a stats overlay (hotkey,
  off/compact/full, above the game image: presented FPS and the game's VSync-wait logic rate, frame
  time p50/p99/worst, CPU time split game / SDK+render / audio / present, GPU time if SDL3 gives it,
  audio fill and underruns, internal resolution, loaded images, game state by name, play time from
  the save record, session time, host RSS; under 0.2 ms per frame on, zero off) and a console
  (`stats`, `fps cap`, `frame step`, `pause`, `speed <x>`, `screenshot`, `vram dump`,
  `log <cat> <level>`, `report`, `set <key> <value>`; state-changing cheats only in dev builds),
  with `--report`, `make progress` and the bench reading the same counters. Their details are the
  numbered items below.

## Next steps, in order

Owner order of 2026-12-07 (coordinator messages):

1. **Meson, file merge and module review, in one pass.** Move the build from CMake to Meson (one
   `meson.build` per layer, `declare_dependency` per layer so a layer sees only what it may use;
   generators as `custom_target` with explicit outputs, the unit probe a build step that fails
   loudly; `meson.options`; `cross/` files for i686 Linux and MinGW i686; `meson test` suites;
   `make` verbs unchanged). Research first from Meson's manual: SDL3 from WrapDB or system with
   static fallback; PsyZ through `cmake.subproject()` or a short hand-written `meson.build` (measure
   which is less fragile; the local PsyZ patch must apply to a build-directory copy). Prove
   equivalence (`make check`, slice, soak, Windows cross-build and wine map test), record
   clean/incremental build time and build-definition lines before → after in `status.md`, then
   delete CMake. In the same pass: one `.cpp` + one public header per real module, `tools/` as one
   generator entry point with subcommands, tests one file per layer; the 300-line rule becomes "one
   module, one file, readable top to bottom"; the final module list (name, owns, may depend on) in
   `architecture.md`, enforced by the build; delete code nothing needs and report lines per module
   before → after. If Meson is clearly worse here, stop and report the evidence. Build speed is a
   target, measured before → after in `status.md`: clean build, no-op rebuild (under 1 s), one-file
   rebuilds for a port `.cpp`, one game unit and a decomp header many units include. Measure each
   trick and keep only what helps: ccache with stable generated sources, unity/PCH for port code,
   `debugoptimized` for dev and LTO only in release, mold or lld for the final link, generators that
   write only on change, no configure-time work that scales with the decomp, per-overlay object
   libraries, parallel `meson test`.
1. Decomp path independence (with the Meson pass): the decomp renames its tree family by family
   (map: `/home/rcorreia/.cache/bof3-swarm/paths-1207/MAP.tsv`). Key every per-unit list
   (`src/game/inside_object_units.txt`, `src/game/unit_fixes.toml`, `party_cursor_view.h`) by image id and
   function name or derive it from the decomp's build output, never by decomp file path. Until then,
   keep the decomp pinned and bump across the rename deliberately with the map.
1. Game-code policy (owner): fix game code in the decomp as a byte-keeping cleanup (request in
   `DECOMP-FIXES.md`); a port patch only when the decomp cannot take it, marked "until decomp fix X"
   in the hack table and deleted when it lands. Bump the decomp pin each milestone and prune what it
   made unnecessary (decomp #3598 signatures, #3600 SaveData members are landing).
1. Task 2(a): done (PR #3); see the correctness lane section.
1. Task 2(b): the approved PsyZ one-word-tag patch (`patches/psyz/0001-psyq-tags.patch`, 32-bit,
   applied to a build copy) with the ABI record test; delete the 36-entry bridge and its renames;
   `docs/psyz-notes.md`.
1. Rendering, each an option in `bof3.toml`, off by default, live from the settings overlay, 1x
   faithful stays the reference: internal resolution 2x–8x (VRAM-reading effects correct or 1x for
   that frame); perspective-correct texturing, sub-pixel vertices, seams, dithering toggle with
   24-bit output; a pixel-art-respecting texture filter (3D, optional for 2D/UI); widescreen as
   specified; one post-process stage on the final image (default `none`: presets sharp-bilinear,
   scanlines, subtle CRT, LCD grid, light sharpen; check first whether a small well-licensed library
   such as librashader runs an existing preset format through SDL3's GPU API, else a handful of
   short shaders on PsyZ's present path; never on during comparisons). PsyZ first, then the port's
   adapter; list what needs a PsyZ change. Per item: a before/after screenshot pair in
   `build/observe` and the `--bench` frame-time cost.
1. Acceptance bar for rendering and QOL (owner): native and clean, no new hack-table rows (ask the
   coordinator first). Audio: PsyZ first, then measured against psx-machine's SPU output; optional
   higher-quality resampling, accurate ADSR/reverb, full-quality XA/CD audio, a clean SDL3 mixer;
   record each adopted library's licence (permissive preferred, ask before GPL). Rendering: handle
   CLUT textures, texture pages, framebuffer-as-texture and 4/8/15-bit formats at higher
   resolutions; study DuckStation, Beetle PSX HW and PGXP from their primary docs for approaches,
   not code. Input: keyboard and controllers with hot-plug and an in-game settings overlay that
   views and changes bindings and every setting live, writing `bof3.toml` (documented). QOL: the IN
   and OPT rows of `briefs/port-qol.md`.
1. Task 2(c): the time-boxed free-layout prototype with a go / not-yet recommendation.
1. Task 2(d): the review items that still matter under that recommendation; replace
   `PORT_EMI_ARCHIVE_LOADED()` with a wrapper around the loader function.
1. Task 3: the scripted `--input` new-game route under lockstep.

Still open from PR #1 (`refs/pull/1/head`, branch `pr-1`): logo through `Exec` and `stream.cpp`; the
SEQ/VAB player. PsyZ leaves `_SsSeqPlay`, `_SsNoteOn`, program change and the controller handlers
`NOT_IMPLEMENTED` (its PsyQ sequencer units are still `INCLUDE_ASM`), so music needs them; sound
effects run through PsyZ's C voice manager and only needed the audio device opened at start (done).
They land after a reference comparison (logo VRAM frames, the SPU write stream) and without the
extra 24 PsyZ renames: serve the missing names from one port file once the tag patch has removed the
rename mechanism, or patch PsyZ's stubs out in the same local patch with the owner's go.

## Windows

`cmake --preset windows-x86` with `i686-w64-mingw32` on Linux builds the whole game. Locally, a
container with the cross compilers, cmake, ninja, python3 and `patch` works; mount the decomp at its
own path (compile_commands holds absolute paths). Docker here needs `--network host`. `wine` runs
the static executables.

## Open decisions

- PsyZ one-word-tag build option (PsyZ notes in `status.md`): needs the owner's go. Third-party
  patches stay at 0 until then. The PsyZ-header measurement is in `status.md`.
- Default dialect stays `gnu89` until the decomp's prototypes land. `gnu17` needs `-fpermissive`
  today (673 units otherwise).

## Briefs

- `/home/rcorreia/.cache/bof3-swarm/briefs/port-product.md`, `port-architecture.md`, `port-qol.md`
- `/home/rcorreia/.cache/bof3-swarm/port-study-1207/REPORT.md`
- Lane outputs: `/home/rcorreia/.cache/bof3-swarm/port-1206/` (`DECOMP-FIXES.md`, `BOUNDS.tsv`,
  hazard lists)

## Platform lane report 2026-12-07 (Meson migration in progress, branch `platform/meson`)

Baseline (CMake, `-j6`, no ccache installed): clean configure and build 48.5 s; no-op rebuild 58 ms; one port `.cpp` 1.2 s; one game unit 0.6 s; a header many units include (`include/common.h`) 14.4 s. Build definitions: CMake 538 lines (`CMakeLists.txt`, `cmake/game.cmake`, toolchains, presets); Meson 360 lines in 10 files.

Done on the branch: `meson.build` per layer with `declare_dependency`; `meson.options`; `cross/i686-linux.ini` and `cross/i686-mingw.ini` (the MinGW file is untested here, no MinGW compiler on this machine); configure is 10 s with SDL3's CMake configure included, and the unit list comes from the decomp's compile database without compiling anything (`tools/gen_image.py units`; `tables` is the build step); `tools/psyz.py` reads PsyZ's source list from its CMakeLists so no PsyZ source is listed twice; shims and the `-fno-dse` list are keyed `image:function` (`tools/unit_keys.py`), no decomp path left (one stale entry, `cd_on_ready.c`, was never a unit and is gone); CMake files deleted; Makefile verbs rewired.

SDL3 decision (measured): WrapDB SDL3 3.4.14 does not cross-build to i686 here (it links the 64-bit libusb), and no 32-bit system SDL3 exists, so SDL3 is the pinned submodule through `cmake.subproject()`.

Open, the build does not link yet: with the full project, Meson's CMake module returns an SDL3 archive of 24 protocol objects instead of 324 (a standalone test project with the same options gets all 324). Not yet found; try `cmake.subproject` options one by one, or build SDL3 with a plain `custom_target` running cmake. After that: run `make check`, soak, `bench.sh` numbers for Meson (script in the lane scratchpad: no-op, port cpp, game unit, wide header), then `tools/shim_units.py` needs rewiring (it read the old probe; `make shims` is not in `check` now), the CI files need a Meson job (needs workflow scope), docs/architecture.md needs the module list.

Not started (owner asks received, in order): module merge and naming review, comment stripping, tools folded into one entry point, architecture-neutral build, settings registry and command line, overlay with save states, stats, audio, rendering options, drop-in test, release and debug build types, power and 60 fps measurements.
