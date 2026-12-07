# Status

Checked 2026-12-07 against decomp `182b2c9` and PsyZ `00fb42e`. `make check` with `BOF3_DISC` set
reproduces the measured lines.

## Definition of done

"A fully working port end to end: all features, native, faithful, with improved rendering." Each
line has the test that decides it; a line passes only when its test runs in `make check` or CI.

State: **pass**, **partial** (the test exists and passes on part of the scope), **fail** (the test
exists and fails), **not started** (no test yet).

### 1. End to end

Acceptance: scripted input routes under lockstep at 1x, one per area of the game.

| line                                                | test                                                   | state       |
| --------------------------------------------------- | ------------------------------------------------------ | ----------- |
| boot to title                                       | `make slice`: title VRAM against psx-machine, CUE+tree | partial     |
| new game to the first field map                     | lockstep route `new-game`                              | partial     |
| field, towns, world map                             | lockstep routes per chapter                            | not started |
| random and boss battles                             | lockstep route `battle`                                | not started |
| menus, shop, camp                                   | lockstep route `menus`                                 | not started |
| fishing and other minigames                         | lockstep route per minigame                            | not started |
| fairy village, masters and skills, dragon forms     | lockstep routes                                        | not started |
| cutscenes, movies (MDEC)                            | lockstep route with a movie                            | not started |
| XA and SEQ music, sound effects                     | SPU write stream against psx-machine                   | not started |
| save and load on memory cards                       | route saves, reloads, card bytes compared              | not started |
| every EMI loads with no disc swap                   | load each EMI entry, image installed                   | not started |
| game over, credits                                  | lockstep routes                                        | not started |
| editor and observe routes as extra coverage         | the decomp's routes replayed under lockstep            | not started |
| coverage: images exercised under lockstep (of 428)  | `tools/lockstep --coverage`                            | not started |
| coverage: functions executed natively at least once | `--coverage` counter per function                      | not started |

### 2. Native

| line                                        | test                                               | state                  |
| ------------------------------------------- | -------------------------------------------------- | ---------------------- |
| every game function has a native body       | `bof3 --list-missing` prints nothing               | partial: logo SDK only |
| the bridge list is empty in a release build | release build refuses `--bridge`; bridge log empty | not started            |
| zero faults on the hot path                 | fault counter at exit is 0 on every route          | partial: 12 low reads  |
| no original EMI code executed               | code bytes never in RAM: `tools/strip_test.sh`     | pass to the title      |

### 3. Faithful

| line                                                    | test                                               | state       |
| ------------------------------------------------------- | -------------------------------------------------- | ----------- |
| frame pacing per video mode, the VSync counts waited on | `--bench` frame log against psx-machine's VSyncs   | not started |
| CD and XA timing the game depends on                    | sector delivery per VSync against the drive's rate | partial     |
| SPU reverb, ADSR, pitch as PsyZ gives them; gaps listed | SPU write stream, then a short waveform check      | not started |
| digital and analog pad, vibration if the game uses it   | input route under lockstep                         | not started |
| saves byte-compatible with .mcr/.mcd card images        | import, save, export, compare blocks               | not started |

### 4. Playable from the drop-in binary

| line                                                                                                                       | test                                                                                  | state       |
| -------------------------------------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------- | ----------- |
| presentation: integer and aspect scaling, hi-DPI, vsync, sharp                                                             | options test plus a screenshot at each scale                                          | not started |
| VRAM reads and copies correct at 1x (transitions, captures)                                                                | capture test per call site against reference VRAM                                     | not started |
| the same effects correct at 2x and 4x, or fall back to 1x                                                                  | the capture tests at 2x and 4x, downsampled                                           | not started |
| internal resolution and enhancements, off by default                                                                       | screenshots at each setting; lockstep stays at 1x                                     | not started |
| widescreen: wider field of view in 3D scenes, 2D screens 4:3 centred, per-scene fallback, never stretched                  | screenshots per scene type; the game's 4:3 culling sites listed and patched minimally | not started |
| audio: music (SEQ), effects, XA, movie sound                                                                               | SPU write stream against psx-machine on the route                                     | not started |
| controllers detected and re-detected on the fly, plus keyboard                                                             | hot-plug test with SDL's virtual joystick                                             | not started |
| saves: memory-card image (.mcr) and friendly text (`bof3 save export --format toml\|json`), re-import with checksums fixed | round trip on a card image from the route's save point                                | not started |

### 5. Quality of life

Optional and off by default, except the presentation basics: the IN and OPT rows of `docs/qol.md`.

## The three numbers

| number                                                              | before |                                    now |
| ------------------------------------------------------------------- | -----: | -------------------------------------: |
| game functions with no native body (12,352 total; 112 logo SDK out) |  2,890 |                                      0 |
| frames in lockstep on the route (boot, title, new game, field map)  |      0 |                                      0 |
| hacks (the table below)                                             |      — | 15 shimmed units, 0 patches, 0 dropped |

Pointer-clean counters (the design study of 2026-12-07; they fall as the decomp types its data):

| counter                                         |    now |
| ----------------------------------------------- | -----: |
| untyped pointer words in retail data            | 10,755 |
| arena uses (pointers into game-managed buffers) |   ~470 |
| pointer/integer cast sites in the game's C      |  1,837 |

`bof3 --list-missing` lists only the 112 SDK copies inside the logo program, which the port skips
(`Exec` stub). Every unit builds with no port patch; the resident statics reach native code through
their aliases.

## Hacks

Every mechanism the port needs beyond compiling the game and linking PsyZ. A new one lands only with
a row here and a way to zero. `make hacks` regenerates the table from the build and the last slice
log; `make shims CHECK=1` (in `make check`) fails when `src/game/unit_fixes.toml` holds an entry the
current decomp no longer needs.

<!-- hacks:begin (tools/hacks.py writes this table) -->

| kind                                              |       count | why it exists                                                                                                                                                                                                                                                                                                                                                                             | how it goes to zero                                                          |
| ------------------------------------------------- | ----------: | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | ---------------------------------------------------------------------------- |
| unit shim: `includes`                             |           9 | a header forced in first so a hidden name keeps its prototype                                                                                                                                                                                                                                                                                                                             | goes with its `hide`                                                         |
| unit shim: `hide_in`                              |           1 | two headers disagree (a matching-only `volatile` view against the plain one)                                                                                                                                                                                                                                                                                                              | the decomp keeps the matching view under `#if defined(MATCHING)`             |
| unit shim: `declare`                              |          11 | a call before the unit's `static` definition (an implicit `int f()` in C89)                                                                                                                                                                                                                                                                                                               | the decomp's linkage work: a prototype ahead of first use                    |
| unit shim: `hide`                                 |           9 | the unit redeclares a header's name with another type or qualifier                                                                                                                                                                                                                                                                                                                        | one declaration in the decomp                                                |
| hand-written unit shim header                     |           1 | `party_cursor_view.h`: a unit-local view the generator cannot express                                                                                                                                                                                                                                                                                                                     | the decomp gives the name one declaration per byte width                     |
| PsyZ names renamed in its archive                 |          37 | PsyZ's GPU records are wider than PsyQ 3.7's; its versions move to `psyz_*`                                                                                                                                                                                                                                                                                                               | PsyZ serves PsyQ 3.7 layouts (upstream, with the owner's go)                 |
| SDK entry on retail layouts (struct-width bridge) |          36 | packets, ordering tables and DRAWENV in the game's 32-bit layout                                                                                                                                                                                                                                                                                                                          | as above; then these files go                                                |
| SDK entry PsyZ lacks, served by the port          |          16 | `ApplyMatrixSV`, `CdSearchFile`, `ChangeTh`, `CloseTh`, `EnterCriticalSection`, `ExitCriticalSection`, `GetSp`, `MulMatrix2`, `OpenTh`, `SetInitPadFlag`, `SetSp`, `SsSepPause`, `SsSepReplay`, `SsSetAutoKeyOffMode`, `SsUtAutoVol`, `__main`                                                                                                                                            | upstream each to PsyZ                                                        |
| stub: `Exec (logo movie skipped)`                 |           1 | should run LOGO.EXE (the logo movie) as a native module, then return; logs once when hit                                                                                                                                                                                                                                                                                                  | implement it                                                                 |
| stub: `SsSepSetDecrescendo`                       |           1 | should fade one SEP sequence's volume down over a number of ticks; logs once when hit                                                                                                                                                                                                                                                                                                     | implement it                                                                 |
| stub: `SeAutoVol`                                 |           1 | should ramp a sound effect's volume over time; logs once when hit                                                                                                                                                                                                                                                                                                                         | implement it                                                                 |
| fault handler: low read                           |           1 | `EMI_NextEntry` (emi.c:337) reads 0x00000000 (kernel RAM on the PS1); the host cannot map the first 64 KB, so the access runs once on the KSEG0 copy                                                                                                                                                                                                                                      | stays while retail reads kernel RAM through a null pointer                   |
| port patch to a game unit (`patches/`)            |           0 | none                                                                                                                                                                                                                                                                                                                                                                                      | each header names the decomp change that drops it                            |
| resident static aliased (`bof3_static_<ADDR>`)    |         111 | a retail table points at a `static` of the executable or GAME.EMI #0                                                                                                                                                                                                                                                                                                                      | stays: the alias is how the image table names a file-local function          |
| compiler switches that keep the PS1 meaning       |           4 | `-fno-aggressive-loop-optimizations`: retail loops index past a declared size (`tools/survey.py bounds` lists the sites); `-fno-isolate-erroneous-paths-dereference`; `-fno-tree-dse -fno-dse` on the 49 units of `src/game/inside_object_units.txt` only: stores through a name declared inside a larger object (`Game_PlaceParty`, `&D_80145EC8 - 1` in `g_Game`) are deleted otherwise | the decomp declares the retail sizes and one object per retail object        |
| thunk traps (`int3` after each entry thunk)       | 1 mechanism | stops a jump into the middle of a function or a call with no native body, by name                                                                                                                                                                                                                                                                                                         | stays as a diagnostic; never hit on a passing route                          |
| fixed-address memory (RAM, scratchpad)            |  2 mappings | retail data holds absolute PS1 pointers                                                                                                                                                                                                                                                                                                                                                   | inherent to the 32-bit host form; `docs/architecture.md` has the later forms |
| prelude macro (`KERNEL_RAM` to KSEG0)             |           1 | the kernel block's physical address is in the host's unmappable first 64 KB                                                                                                                                                                                                                                                                                                               | the decomp's `KERNEL_RAM` uses KSEG0                                         |
| kernel RAM seeded (TCB table pointer)             |           1 | the game reads the BIOS's thread table pointer                                                                                                                                                                                                                                                                                                                                            | stays: it is BIOS state, not game code                                       |
| overlay statics globalised (objcopy prefix)       | 1 mechanism | a retail table may point at a `static` function; static data sits at its PS1 address (tools/static_data.py); overlays share names                                                                                                                                                                                                                                                         | stays: it is how one binary holds 412 overlays                               |
| patches to third-party code                       |           0 | PsyZ, SDL3, toml++ and minicoro are used at their pinned commits                                                                                                                                                                                                                                                                                                                          |                                                                              |
| environment                                       |           3 | i686 multilib toolchain; uv for the pinned formatters; a decomp checkout built at the same commit (its `build/meson` ELFs)                                                                                                                                                                                                                                                                | `make doctor` checks them                                                    |

<!-- hacks:end -->

## Owner criteria

### Simple

| measure                             | target            | now                                                           |
| ----------------------------------- | ----------------- | ------------------------------------------------------------- |
| lines per layer                     | about 600 or less | os 94, core 547, disc 571, dev 437, sdk 820, game 31, app 233 |
| mechanisms with two implementations | 0                 | 0 (threads: minicoro only)                                    |
| files over 300 lines                | 0 in `src/`       | 0 in `src/`; `tools/gen_image.py` 327                         |
| clang-tidy findings                 | 0                 | 0 (191 before the quality pass)                               |

`sdk` is over: it is one file per PsyQ library the port serves, and the GPU's 36 retail-layout entry
points alone are 367 lines.

### Performant

`--bench` reports these; not started.

- frame CPU time (mean, 99th percentile);
- time from start-up to the title;
- overlay activation time (per copy entry that brings an image);
- faults on the hot path (low reads only; overlays activate from the copy handler);
- release flags (`-O2`, no debug diagnostics).

### Just works

| item                                                                                                                    | state                        |
| ----------------------------------------------------------------------------------------------------------------------- | ---------------------------- |
| one clear message (SDL message box and log) for a wrong disc, a missing GPU feature, an unserved function, a bad config | log only                     |
| gamepad hot-plug                                                                                                        | PsyZ default                 |
| window resize, fullscreen, hi-DPI                                                                                       | not started                  |
| saves in the per-user folder                                                                                            | not started                  |
| `bof3 --doctor`                                                                                                         | not started                  |
| drop-in: one static executable beside an extracted tree or a .cue/.bin                                                  | partial: dynamic C++ runtime |
| an extracted tree in any case, with or without `;1`                                                                     | pass (`make test`)           |
| never writes into the disc folder; read-only locations work                                                             | pass (nothing writes there)  |

### Easy to work on

- one command per job: `make setup`, `build`, `run DISC=…`, `check`, `test`, `lint`, `format`,
  `missing`, `shims`, `survey`;
- formatting and lint by tool, checked in CI;
- layers as Meson dependencies: a layer sees only the headers of what it links.

## Measurements

`tools/survey.py` reproduces each line (`hazards`, `psyz-headers`, `dialect`), at decomp `a3f3144`.

| scan                                                                | result                                                                                                                                                                                                                                                                                                                              |
| ------------------------------------------------------------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| reads past a declared array size (`-Warray-bounds`)                 | 327 sites in 86 files; `BOUNDS.tsv` lists file, line, array, declared size, largest index                                                                                                                                                                                                                                           |
| value-returning functions that fall off their end (`-Wreturn-type`) | 86 sites in 72 files: the area-24 class, v0 on the PS1 against eax here                                                                                                                                                                                                                                                             |
| casts between function types (`-Wcast-function-type`)               | 157 sites in 71 files: the same class when a `void` function is called for its value                                                                                                                                                                                                                                                |
| shifts by the width or more                                         | 0                                                                                                                                                                                                                                                                                                                                   |
| uninitialised reads (definite / maybe)                              | 6 / 3                                                                                                                                                                                                                                                                                                                               |
| PsyZ's SDK headers in place of PsyQ 3.7's                           | 1,503 of 1,615 units fail, almost all through 3 record asserts in shared headers: `GfxFrame` (size, `ot` offset) and `PanelQuadPrim`; also 14 libsnd internals PsyZ lacks (`_SsNoteOn`…), `XF_HDR`, `srand`'s prototype, a `"psyq/libgte.h"` include by path (2 files) and PsyZ's `STATIC_ASSERT` macro colliding with the decomp's |
| `-std=gnu17`                                                        | 673 of 1,615 units fail: implicit declarations (174 sites), incompatible pointer types (476), int/pointer conversions (85)                                                                                                                                                                                                          |
| `-std=gnu17 -fpermissive`                                           | 0 fail                                                                                                                                                                                                                                                                                                                              |
| `-std=gnu23 -fpermissive`                                           | 64 fail: 88 calls through unprototyped `()` declarations, which C23 reads as `(void)`                                                                                                                                                                                                                                               |

## How far the game runs from source

- **Reached: the title screen**, from the disc image and from the extracted folder. Its VRAM matches
  psx-machine running the retail code at the PS1's 5-bit colour depth.
- **Then: the attract scene runs past frame 3000** with no input (`Dauna Mine`, the intro text). Its
  crash in `Area_FindOverlappingActor` was GCC removing the exit test of a loop that indexes 34
  actor slots of a 30-entry array; `-fno-aggressive-loop-optimizations` closes the class, and
  `tools/survey.py bounds` lists the 480 sites in 106 files where retail indexes past a declared
  size. Program images activate from the EMI copy handler when their copy entry completes.
- **Scripted route (`tests/routes/new-game.txt`, `--input`)**: title, New Game, the default name,
  the Dauna Mine prologue, the first battle (the whelp against Mogu and Gary, frame 4,133), then the
  whelp under player control in area 24 from frame ~9,000; the script has no movement after that. 12
  of 428 program images exercised. The name-entry screen matches psx-machine at 0.982 in both
  display buffers (the same presses, shifted by the skipped logo; the interpreter has no memory
  card, so it needs one more Cross).
- **With random input (`--seed`)**: seeds 1001-1004 reach 6,000 frames (12 images, a battle).
- **Stubs hit:** `Exec` (the logo movie is skipped), `SsSepSetDecrescendo`. Low reads (seed 1001,
  6000 frames, 12 instructions): `EMI_NextEntry` (0x0), `EMI_VABLoadBody`, `Area_DrawGridActors`
  (0x32) and `Battle_TurnNextPick` (0x8 to 0x32), all through null pointers into kernel RAM, as on
  the PS1. Each runs once on the KSEG0 copy with the base register put back after it; before
  2026-12-07 the register stayed rebased, which hid 6 of these sites and changed the game's next
  null test.

## Silent-bug fixes (adversarial review of 2026-12-07)

| finding                                     | before                                    | now                                                                                       |
| ------------------------------------------- | ----------------------------------------- | ----------------------------------------------------------------------------------------- |
| overlay static data at host addresses       | 357 statics in host `.data` (308 mutable) | 6 (compiler switch tables, const); data reloads with its image                            |
| resident static data at host addresses      | 6                                         | 6, none referenced from code (only from tables at PS1 addresses)                          |
| low read rewrites a live register           | base register left at KSEG0               | one instruction on KSEG0 under the trap flag, register restored                           |
| libsnd state written where PsyZ never reads | 6 SDK members built as game C, 5 renames  | 0: PsyZ serves them; the port serves `SsUtAutoVol`, `SsSetAutoKeyOffMode` on PsyZ's state |

## PsyZ overlap suspects (checked 2026-12-07)

| suspect                                             | finding                                                                                                 | now                                                                                       |
| --------------------------------------------------- | ------------------------------------------------------------------------------------------------------- | ----------------------------------------------------------------------------------------- |
| `DrawOTag` overflows PsyZ's 0x4000-word GP0 queue   | peak 5,345 words in one `DrawOTag` (seed 1001, 4000 frames, battle); `Psyz_GpuWriteGP0` drops when full | `DrawOTag` calls `Psyz_GpuExeque` before passing 0x2000 words; never reached so far       |
| PsyZ's `ClearImage` overtakes queued words          | not a divergence: `psyz_clr` goes through `GPU_Enqueue` into the same queue, in order                   | no change                                                                                 |
| `SetDefDrawEnv` dfe                                 | the bridge set 0; PsyQ sets `h <= 256` on NTSC (the game: 240, so 1)                                    | `h <= 256`                                                                                |
| `MulMatrix2`, `ApplyMatrixSV` without IR saturation | plain C products                                                                                        | PsyZ's GTE (`SetRotMatrix`, `rtv0`, `stsv`): IR saturation, FLAG, the rotation matrix set |
| GTE OFX/OFY fractions dropped                       | inside PsyZ                                                                                             | deferred: a PsyZ change                                                                   |

Seed 1001 reaches 6000 frames with the same 12 images and the slice passes after these changes.

## Sanitizers (ASan + UBSan, 2026-12-07)

A development build of the whole game with `-fsanitize=address,undefined` (`--param asan-globals=0`:
static data sits at PS1 addresses) over seeds 1001-1004 (6,000 frames each) and the new-game route
(8,000 frames):

| class                                  | sites | cause                                                                                                                             |
| -------------------------------------- | ----: | --------------------------------------------------------------------------------------------------------------------------------- |
| UBSan reports                          |     0 |                                                                                                                                   |
| ASan: read past a stack array, no harm |     2 | `Battle_ProjectRange` passes `s16[3]` as an `SVECTOR` (the pad half-word); `UI_TextDrawGlyphs` tests one byte past a 5-byte label |
| ASan: anything else                    |     0 |                                                                                                                                   |

Both are retail reads that change no result; the first is a decomp declaration fix.

## Loader checks (2026-12-07)

- Compressed EMI entries (types 1, 2; 65 on the disc) decode to their TOC first word's size at the
  entry's destination; 4 (PLCHAR PL025, PL247, PL257, PL278 at 0x8003B800) cover battle/15's code
  window. The port forgets an image a compressed entry overwrites, as it does for copy entries. None
  load in the first 6,000 frames of seeds 1001-1002.
- Writes into an active image's code window outside the copy path: 0 (every image's window compared
  at each VSync, seeds 1001-1004, 6,000 frames).

## Backlog, in order

1. Bridge (`--bridge`, never in a release): an interpreter runs functions with no native body and
   logs them.
1. Lockstep: `tools/lockstep`, psx-machine and the port on one input script, RAM compared per frame.
1. The route: new game to the first field map; then save backends and `bof3 save` at the first save
   point.
1. Input and quality of life; presentation; sound.
1. VRAM transition audit, in parallel once lockstep captures exist.

## Quality of life

`docs/qol.md` is the reviewed catalogue (IN, OPT, ASK, LATER, NO) and its build order, which starts
after the game runs. Every IN and OPT row becomes a line here when its build step starts.

## PsyZ notes (upstreamable, not filed)

- PsyQ packet layouts on a 32-bit host (needs the owner's go; third-party patches stay at 0 until
  then): PsyZ widens `P_TAG` and `OT_TYPE` to two words under `__psyz` so a tag can hold a 64-bit
  pointer. A 32-bit build that keeps PsyQ's one-word tag (24-bit address, 8-bit length) works when
  every ordering table and packet lives in mapped PS1 RAM, as this port's do (RAM sits at
  0x80000000, so `nextPrim` restores the high byte). It would let a game call PsyZ's GPU entry
  points with retail-layout packets, which would remove this port's 36 struct-width bridge entries
  and its 42 renames. Proposed upstream as a build option, `PSYZ_PSYQ_TAGS`, off by default.
- libcd raises no per-sector DataReady interrupt for `CdlReadN`; the port delivers them from its
  VSync hook at the drive's rate.
- XA and CD-DA read the CUE's track file directly; only data sectors go through `Psyz_CdSetReadCB`,
  so a host serving sectors itself (the extracted folder) gets no XA audio.
- `Psyz_CdSetReadCB`'s documentation says a negative return falls back to emulation; `CD_ready`
  treats it as a disk error.
- GPU and ordering-table records use PsyZ's widened layouts, not PsyQ 3.7's; the SDK layer carries
  the retail-layout entry points.

## What the decomp must keep stable for the port

- `build/meson/compile_commands.json` lists every unit with its include folders.
- `build/meson/<image>.elf` exists for every image, with typed function symbols (sizes) and the
  retail bytes.
- `config/sdk/library-units.jsonl` marks SDK code ranges; `config/disc.toml` lists the disc files
  with LBA, size and SHA-1.
- `BOF3_PORT` selects the plain path (HAND_ASM models, no `INCLUDE_ASM`); MATCHING helpers stay
  under `#if defined(MATCHING)`.
- Names may change freely: the port generates every name it uses.
