# Architecture

Vanilla++ with QOL: out of the box it plays exactly like the original (game logic, timing, look,
sound) on a modern machine with no friction. The "++" is modern comfort around the game, never a
change to the game itself unless the player turns on an Assist. A feature a fan of the original
would not feel at home with is off by default or out.

How the port runs the decomp's C on a PC, and the rules its own code follows.

## Layers

Each layer is a Meson dependency (`declare_dependency`) that sees only the headers of what it links,
so a dependency against the arrows does not compile.

```text
            app            start-up: settings folder, disc search, address space, SYS_Main
          /  |  \
       game  |  dev        game: the decomp's units, the forced prelude, generated image tables
        |    |   |         dev: fault and trap diagnostics (debug), later the bridge and lockstep
       sdk   |   |         sdk: PsyQ names PsyZ does not serve as the game needs them
      /   \  |   |
  PsyZ    disc  core       disc: CUE/BIN image, extracted tree, identity check
   |        \   /          core: address space, PS-X EXE, program images and thunks, options
  SDL3        os           os: PS1 memory at fixed addresses, page protection
```

| layer  | may use                      | may not use            | tested by    |
| ------ | ---------------------------- | ---------------------- | ------------ |
| `os`   | the OS's memory calls        | everything else        | `make test`  |
| `core` | the C++ library, toml++      | SDL, PsyZ, OS headers  | `make test`  |
| `disc` | the C++ library              | SDL, PsyZ, OS headers  | `make test`  |
| `dev`  | `core`, `os`, signals or SEH | SDL, PsyZ              | `make test`  |
| `sdk`  | `core`, `disc`, PsyZ         | SDL, OS headers        | `make slice` |
| `game` | `sdk` names only (C)         | anything of the port's | `make slice` |
| `app`  | everything                   | —                      | `make slice` |

**Why `os` exists.** SDL3 allocates memory wherever the C library does and has no page protection.
The port needs RAM at 0x80000000 and the scratchpad at 0x1F800000 (retail data holds absolute
pointers), and it needs to mark installed code pages executable. That is `MapFixed` and
`SetExecutable`: `memory_posix.cpp` (mmap, mprotect) and `memory_windows.cpp` (VirtualAlloc,
VirtualProtect), about 30 lines each. Nothing else in a release build is OS-specific: threads are
minicoro coroutines, windows, input and audio are SDL3 through PsyZ.

## Decisions

- **Host form.** A 32-bit x86 process with the PS1 memory map, so retail pointers need no
  translation.
- **The game.** The decomp's C, compiled unmodified as gnu89 with PS1 semantics (unsigned `char`,
  wrapping overflow, no strict aliasing). Generated linker scripts pin globals at their PS1
  addresses, so the data the game loads from the disc is the data its code uses.
- **Program images.** The executable, GAME.EMI #0 and every overlay: 428 images in one binary. Each
  overlay's objects get an image-unique prefix and their `static` functions become linkable
  (objcopy). One binary of all overlays is 7.1 MB stripped and relinks in 0.9 s, so shared libraries
  per overlay would buy nothing.
- **Calls through retail code addresses: entry thunks.** See the life of an overlay.
- **SDK.** PsyZ through its C API. The `sdk` layer replaces the entry points whose records differ
  between PsyZ's layouts and PsyQ 3.7's; PsyZ's versions stay linked under `psyz_` names.
- **Disc.** One interface, two back ends: the CUE/BIN image, and extracted files composed into raw
  sectors by LBA from a layout generated from the decomp's `config/disc.toml`.
- **Fault handler.** Diagnostics, plus one case a release needs: retail reads kernel RAM through
  null pointers, and the host cannot map the first 64 KB. That access runs once on the KSEG0 copy
  under the trap flag and the base register gets its value back, so the game sees the console's
  result and its registers as it left them. The other case, a call into a window loaded since the
  last refresh, goes with the EMI loader wrapper.
- **Static data.** An overlay's `static` data is placed at its PS1 address like its globals
  (`-fdata-sections`, then `tools/gen/static_data.py` names the datum in each relocation), so one
  datum has one home and every load of the image starts from the disc's values.
- **SDK members in the decomp.** A resident unit whose every definition is an SDK function is left
  to PsyZ, so libsnd and libspu state has one owner.

## Machine

`bof3::Machine` (`src/app/machine.h`) is the console the game expects, and the only way game time
advances. The game runs on its own coroutine; PsyZ's `VSync` yields it, so one `RunFrame` is one
`VSync` of the game. Its callers are the shell's loop (pads in, picture and sound out), dev tools
(scripted pads, frame counts, memory reads, image lists) and tests (same input, same state).

```cpp
struct Pads { std::uint16_t port1; };              // PS1 bit order, 1 = held
struct Frame { long number; bool running; };        // VSyncs so far; false once SYS_Main returned

class Machine {
    static std::unique_ptr<Machine> Boot(DiscSource& disc, ExitFn on_exit);
    Frame RunFrame(const Pads& pads);                 // the only input; port 2 is empty
    static bool Read(std::uint32_t address, std::span<std::uint8_t> out);  // RAM, scratchpad
    static bool Write(std::uint32_t address, std::span<const std::uint8_t> in);
    static std::span<const ProgramImage> Functions();  // image, name, PS1 address, native body
    const OverlayRegistry& Images() const;            // which images are active
};
```

To come, in this order: `Frame` gains the picture (the display area at 1x) and the frame's audio
samples once the shell's presenter and mixer read them from it;
`std::vector<std::uint8_t> Snapshot() const` and `bool Restore(std::span<const std::uint8_t>)` (PS1
RAM and scratchpad, PsyZ's data, the game's stack; refused for another build or disc).

Nothing inside the machine reads a device: the pads come only through `RunFrame` (PsyZ polls its own
devices only when no pad was set since the last `VSync`, which `RunFrame` always does). While the
overlay is open the shell does not call `RunFrame`, so game time stops.

## The life of a call

A game call such as `LoadImage(&rect, pixels)` is a C call to a PsyQ name:

1. **Game C.** The unit is compiled as is, with `src/game/bof3_port.h` forced first and the PsyQ 3.7
   headers from the decomp's `include/psyq` (a system include path, the SDK's own files), found
   through `src/game/compat` first.
1. **SDK name.** The linker resolves `LoadImage` to PsyZ's libgpu. A name in
   `src/sdk/psyz_renames.h` (`ClearOTag`, `SetPolyFT4`, …) resolves to the `sdk` layer instead,
   which reads the retail 32-bit packet layout.
1. **PsyZ.** libgpu queues the transfer for its GPU model; libetc's `VSync` presents and runs the
   port's VSync hook (the CD sectors due).
1. **SDL3.** PsyZ's `sdl3_gpu` back end draws with Vulkan, Direct3D 12 or Metal; `sdl3_gl` is the
   fallback.

A call through a retail pointer, `handlers[state]()`, jumps to a PS1 address. The registry put a
`jmp rel32` there, so it lands in the native body, `static` or not.

## The life of an overlay

1. The game reads an EMI archive; the `sdk` CD layer serves the sectors from the `disc` layer,
   delivered at the drive's rate from the VSync hook, and the game's ready callback (`CD_OnReady`)
   runs each entry's step through `g_EmiEntryTypes`.

1. All 426 overlays and GAME.EMI #0 arrive as uncompressed copy entries (type 0, 605 on the disc).
   The port puts its own handler in that table slot and at `EMI_LoadToRam`'s PS1 entry
   (`src/app/program_loader.cpp`). On an entry's first sector it forgets every active image whose
   code range the entry overlaps, then names the image by (destination, first word) from the
   generated table: the TOC row's `first_word` equals the payload's first word on all 2,623 copy
   entries, and no two images share a key.

1. While the entry copies, `CdGetSector` (sdk) writes the bytes of the image's code range to the
   retail-code shadow the difftest reads instead of RAM. Code is one contiguous range per image (the
   span of its functions; no data label inside any of them), so the data around it lands as usual.

1. When the last sector is in, the registry activates the image: `int3` over its code range, a
   5-byte `jmp rel32` at each function entry, its pages executable. The executable is activated at
   start from its function list. Static data needs no reset: every datum of an overlay sits at its
   PS1 address, so each load starts from the disc's values.

1. Calls through the overlay's tables and headers reach native code. A jump into the middle of a
   function, a call to one with no native body, or a call into a window with no active image stops
   with its name.

1. The code bytes are never needed: an extracted disc with every program image's code zeroed renders
   the same VRAM as the real one (a one-off proof, tool removed).

## Generated and declarative inputs

All generated files are written under `build/*/gen` at build time and never committed.

| input                                   | kind        | becomes                                                                      |
| --------------------------------------- | ----------- | ---------------------------------------------------------------------------- |
| decomp `tools/emit_units.py`            | run         | the unit list: image and source of each C file (`gen_image.py units`)        |
| decomp `build/meson/*.elf`              | read        | `program_images.cpp` (layouts, sizes, bodies) , `overlays.ld`, `resident.ld` |
| decomp `config/sdk/library-units.jsonl` | read        | `sdk_names.txt` (which code is SDK)                                          |
| decomp `config/disc.toml`               | read        | `disc_layout.cpp` (layout and identity)                                      |
| `src/game/unit_fixes.toml`              | declarative | `gen/unit_fixes/*.h`, forced into failing units                              |
| `src/sdk/psyz_renames.h`                | declarative | `-include` of PsyZ's own build, so it defines the renamed names              |
| the failing units (`make shims`)        | measured    | `unfixed.tsv`, new `unit_fixes.toml` entries                                 |

## Settings and saves

- **One configuration file, `bof3.toml`.** Everything is a table in it: `[video]`, `[audio]`,
  `[input.keys]` and `[input.pad]` (hot-reloaded while the game runs), `[disc]`, `[window]` (the
  remembered size), `[saves]`. No second config file and no JSON parser. The port writes the file
  only for what the user changed through the UI (window size, a picked disc folder), keeping
  comments and unknown keys where toml++ allows; `bof3 --write-config` writes a commented template
  of the defaults.

- **Saves.** The canonical save is the binary memory-card image (`.mcr`, byte-compatible with
  emulators). `bof3 save export` writes an editable TOML form (field names from the decomp's
  `SaveData` record) and imports it back; `--format json` is output only, for scripts. A user
  touches `bof3.toml`, the card images, and exported saves when asked for.

- **The log, `bof3.log`.** Written by `src/core/log.cpp` in the user folder (this run and
  `bof3.previous.log`); read by the player and in bug reports. Without it the only record is a
  terminal. Headless runs keep their `report.json` and write no log file.

## Code style

Formatting and lint are tools, not taste: `make format` writes, `make format CHECK=1` and
`make lint` check, and CI runs both.

- clang-format (`.clang-format`): 4-space indent, 100 columns, grouped includes, a blank line
  between definitions, braces always, at most one empty line.
- clang-tidy (`.clang-tidy`): bugprone, performance, modernize, readability, include-cleaner;
  functions of 50 lines or fewer, cognitive complexity 15 or lower. Zero findings.
- Warnings are errors: `-Wall -Wextra -Wpedantic -Wshadow -Wconversion`.
- `meson format` for Meson files; ruff format and ruff check for Python; mdformat for Markdown.
- One responsibility per file and per function.
- Steps inside a function are separated by blank lines; return early.
- Named constants for every number with a meaning; the PS1 source is cited (psx-spx, PsyQ 3.7).
- Errors are values (`bool`, `std::optional`, null); one message path, `Log::Error/Warn/Info/Debug`
  (`src/core/log.h`): what happened, to what in quotes, what the port did or the player can do.
- No exceptions, no RTTI.
- No code comments in the port; a suppression (`NOLINT`) names the check and the reason on the same
  line.

## Rendering

PsyZ renders the PS1 GPU's commands with SDL3's GPU API. The port's rendering work comes in four
parts:

- **(a) Presentation, now.** Integer and aspect-correct scaling, hi-DPI, vsync, nearest filtering by
  default with optional sharp-bilinear, borderless fullscreen; in `bof3.toml` and on the command
  line.
- **(b) Internal resolution, after the first field map.** `--internal-res N` sets PsyZ's multiplier
  (0 is PsyZ's AUTO). It gives 3D more sub-pixel precision.
- **(c) Enhancements, after the first field map,** all optional and off by default.
- **(d) Comparisons at 1x.** Every VRAM dump, lockstep run and screenshot test runs at 1x:
  `--dump-vram` pins it unless `--internal-res` is given.

The risk in (b) is the game treating the framebuffer as data: fades and wipes into battle, the
previous frame captured as a texture, `MoveImage`/`StoreImage` between the display area and texture
pages, CLUT animation, the four blend modes and the mask bit, draw-area changes mid-frame. Each such
call site gets a capture test at 1x against psx-machine and a check at 2x and 4x; one that cannot be
kept correct at a scale falls back to 1x for the frames that need it.

## Later: other architectures

Measured, not planned. Each needs the decomp's help, so they wait for its typed-data work.

- **64-bit (x86-64, arm64).** 113 of 531 game records change size on a 64-bit host; retail images
  hold 8,383 function addresses and 10,388 data addresses as 32-bit words.
- **`__ptr32` and ILP32.** `__ptr32` covers x86-64 only; x32 is rarely enabled; arm64_32 is watchOS
  only. None reaches macOS on Apple silicon.
- **wasm32.** 1,497 of 1,651 units compile with clang for wasm32; the resident images link with
  `wasm-ld`. Function pointers are the hard part: an indirect call on a retail code address needs a
  dispatch (a compiler pass, or a decomp seam routing retail function pointers through one macro).
  It is the only form that reaches every OS and architecture; it comes after the x86 line plays
  start to finish.

## SDK headers

The game compiles against the decomp's `include/psyq` (the PsyQ 3.7 headers as shipped, a system
include path) and its `include/types.h`. PsyZ's headers build PsyZ and `src/sdk` only. The one port
header on the game's path is `src/game/compat/inline_c.h`, found before the SDK's file of the same
name:

- `#include_next <inline_c.h>` keeps every macro the game does not use as the SDK wrote it. The
  SDK's file has no include guard, so a second include would undo the lines below; this header has
  one.
- `gte_ldv0`, `gte_ldv3c`, `gte_rtps`, `gte_rtpt`, `gte_stsxy`, `gte_stsxy2`, `gte_stsxy3` and
  `gte_stszotz` are MIPS inline assembly in the SDK, which a host cannot run. Each is redefined on
  PsyZ's GTE data and command registers; the register numbers and commands are the macro's own.

No other SDK header is replaced. `asm.h` needs no stand-in: the game builds with `-DLANGUAGE_C`,
which hides the register names that collide with C members.
