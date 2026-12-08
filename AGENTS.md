# Agent guidance

## Repo & workflow

- Keep the primary checkout on a clean, fast-forwarded `main`. Develop changes in a git worktree on a topic branch and merge through GitHub PRs.
- Keep `third_party/bof3-decomp` read-only. Report upstream 64-bit decomp or manifest bugs to `bof3-decomp` and refresh the submodule with `make update`.
- Format PR bodies with exact H2 headings `## What`, `## Why`, `## Checks` in that order (`pr / title-and-body` enforces this).
- Author commits and PRs as the repository owner only; omit `Co-authored-by` trailers.

## Architecture boundaries

The layer DAG is enforced by `arch_rules.txt` via `make lint`. Read [docs/architecture.md](docs/architecture.md) before moving files across layers or adding cross-module dependencies.

- **Strict GPU boundary**: GPU code (`src/psx/gpu*`) performs only GPU work (VRAM, GP0/GP1/OT/primitive decoding & rasterization, display present) behind a narrow interface. Keep SDL event loops, window/app lifecycle, audio, CD, input/pads, scheduler, save states, and overlay/UI logic in their own modules outside GPU.
- **Game-agnostic & prefix-agnostic runtime**: Keep `src/core/`, `src/psx/`, and `src/engine/` free of game names, disc/archive formats (`EMI`, `SLUS_004.22`), or symbol prefixes (`bof3_`, `Game_`, `Battle_`, `Area_`, `D_801`). Drive game-specific symbols and layouts from the declarative manifest (`exports/port_manifest.json`) and a thin `src/game/` adapter.
- **Non-blocking & fast hot paths**: Keep every host subsystem non-blocking (disc/CD I/O, XA/ADPCM/SPU mixing, gamepad hotplug/polling, GPU staging/present, overlay loading, save I/O). Use fast inline helpers on hot paths (VRAM/SPU/GTE loops, lock-free SPSC rings, multi-buffered GPU staging) and keep code readable with intentional spacing.
- **Shader & platform policy**: Target Vulkan SPIR-V as the single shader source of truth across Linux, macOS, and Windows (MinGW + MSVC/ClangCL). Keep cross-platform code minimal and centralize OS `#ifdef`s in `src/core/`.
- **Faithful defaults**: Keep vanilla PS1 behavior as the default; expose enhancements, debugging views, and silent/fast test modes behind explicit settings or CLI flags.
- **Input & event routing**: Pump host events once per frame on the main thread, dispatch in deterministic consumer order (System/Lifecycle -> Window -> Input -> Overlay -> Game), keep Dear ImGui on manual gamepad handles owned by `InputManager`, and keep hotplug/focus transitions non-blocking.
- **Overlay data integrity**: Let `EMI_LoadToRam` / `EMI_SectorCopy` populate `bof3_overlay_bss` for loaded overlays so `.rodata`/`.data` strings, fonts, and sprite tables stay intact alongside native C bindings until upstream `bof3-decomp` exports every symbol natively.

## Testing & verification

Run automated and background executions silently with `SDL_VIDEO_DRIVER=offscreen SDL_AUDIO_DRIVER=dummy` so desktop windows and host audio never leak.

Before pushing or calling work done, pass every gate cleanly:

1. `make format CHECK=1`
2. `cmake --build --preset linux-x64 -j`
3. `cmake --build --preset linux-x64 --target all_verify_interface_header_sets -j`
4. `SDL_VIDEO_DRIVER=offscreen SDL_AUDIO_DRIVER=dummy ctest --preset linux-x64 --output-on-failure`
5. `make lint` (clang-tidy, `arch_rules.txt`, ast-grep)
6. When touching rendering, overlays, input, or boot/gameplay paths, capture and visually inspect offscreen Vulkan screenshots (`--headless --shot ...`) against a real disc image.

## Reference pointers

- [docs/architecture.md](docs/architecture.md) — layer responsibilities, memory layout, and overlay binding design.
- [docs/settings.md](docs/settings.md) — config keys and generated controls table (regenerated when changing `kActionSpecs`).
- [docs/porting.md](docs/porting.md) — 64-bit portability patterns and decomp handoff rules.
- [CONTRIBUTING.md](CONTRIBUTING.md) — toolchain versions, presets, and formatting/lint commands.
