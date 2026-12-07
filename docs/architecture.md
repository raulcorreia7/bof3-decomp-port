# Architecture

Vanilla++ with QOL: out of the box it plays exactly like the original (game logic, timing, look,
sound) on a modern machine with no friction. The "++" is modern comfort around the game, never a
change to the game itself unless the player turns on an Assist. A feature a fan of the original
would not feel at home with is off by default or out.

How the port runs the decomp's C on a PC, and the rules its own code follows.

## Layers

The port is organized into four flat folders under `src/`. Each folder is a CMake target with an
explicit `FILE_SET HEADERS` interface, and `arch_rules.txt` enforces the layer boundaries via
`ripwire . --arch=arch_rules.txt`.

```text
          app            startup, settings, input routing, window state, frame clock, dev hooks
        /  |  \
     game  |   \         game: clean-room PsyQ compat headers, C ABI metadata, decomp units
       \   |    |
        \  psx /         psx: PS1 memory map, CD/disc/XA, GPU, SPU/audio, kernel, memcard, snapshot
          \ |
          base           base: platform macros, logging, filesystem, endianness, strings, CRC32, bits
```

| layer  | may use                        | may not use                    | tested by   |
| ------ | ------------------------------ | ------------------------------ | ----------- |
| `base` | C++20 stdlib, thin OS adapters | `psx`, `game`, `app`, SDL/PsyZ | `make test` |
| `psx`  | `base`, PsyZ, SDL3 audio, OS   | `game`, `app`                  | `make test` |
| `game` | C89/C11, `compat/psyq/` only   | `base`, `psx`, `app`, SDL/PsyZ | `make test` |
| `app`  | `base`, `psx`, `game`, SDL3    | PsyZ headers directly          | `make test` |

**Memory mapping in `psx`.** SDL3 allocates memory through the C library and has no page protection.
On 32-bit targets the port maps PS1 RAM at `0x80000000` and the scratchpad at `0x1F800000` (retail
data holds absolute pointers) and toggles execute permission on installed code pages. That is
`MapFixed` and `SetExecutable` in `src/psx/memory_posix.cpp` (`mmap`, `mprotect`) and
`src/psx/memory_windows.cpp` (`VirtualAlloc`, `VirtualProtect`). Threads are minicoro coroutines,
and windows, input and audio use SDL3.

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

1. **Game C.** The unit is compiled as is with `-DTARGET_PSX=0`, `src/game/bof3_port.h` forced
   first, and the port's clean-room PsyQ headers (`src/game/compat/psyq`, a system include path).
1. **SDK name.** The linker resolves `LoadImage` to PsyZ's libgpu. A name in
   `src/psx/psyz_renames.h` (`ClearOTag`, `SetPolyFT4`, …) resolves to `src/psx/` instead, which
   reads the retail 32-bit packet layout.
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
| `src/psx/psyz_renames.h`                | declarative | `-include` of PsyZ's own build, so it defines the renamed names              |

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

- **The log, `bof3.log`.** Written by `src/base/log.cpp` in the user folder (this run and
  `bof3.previous.log`); read by the player and in bug reports. Without it the only record is a
  terminal. Headless runs keep their `report.json` and write no log file.

## Code style

Formatting and lint are tools, not taste: `make format` writes, `make format CHECK=1` and
`make lint` check, and CI runs both.

- clang-format (`.clang-format`): Allman braces, 4-space indent, 100 columns, grouped includes, a
  blank line between definitions, braces always.
- clang-tidy (`.clang-tidy`): bugprone, performance, modernize, readability (including
  `readability-identifier-naming` and `readability-magic-numbers`), include-cleaner; functions of 50
  lines or fewer, cognitive complexity 12 or lower. Zero findings.
- Static checks: `cppcheck`, `ripwire . --arch=arch_rules.txt`, and `ast-grep` rules in
  `tools/ast-grep/`.
- Warnings are errors: `-Wall -Wextra -Wpedantic -Wshadow -Wconversion`.
- ruff format and ruff check for Python; mdformat for Markdown.
- One responsibility per file and per function.
- Steps inside a function are separated by blank lines; return early.
- Named constants (`kPascalCase`) for every number with a meaning; the PS1 source is cited (psx-spx,
  PsyQ 3.7).
- Naming: single `namespace bof3`, `PascalCase` types/functions/methods/enumerators, `m_snake_case`
  private members, `s_snake_case` file-local state, `g_snake_case` external globals,
  `bof3_snake_case` C ABI exports.
- Errors are values (`bool`, `std::optional`, null); one message path, `Log::Error/Warn/Info/Debug`
  (`src/base/log.h`): what happened, to what in quotes, what the port did or the player can do.
- No exceptions, no RTTI.
- No noisy code comments; keep concise single-line notes only on invariants or public contracts, and
  keep `NOLINT` suppressions scoped to C ABI or third-party boundary names.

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

The game compiles against `src/game/compat/psyq/` (`bof3_psyq_compat`, MIT-licensed clean-room
fixed-width headers on `-isystem`) and the decomp's `include/types.h`. PsyZ's headers build PsyZ and
`src/psx` only. See [docs/compat-headers.md](compat-headers.md).
