# Agent guidance

## Workflow

- Keep the primary checkout on a clean, fast-forwarded `main`; develop in a git worktree on a topic
  branch and merge via GitHub PRs.
- Keep `third_party/bof3-decomp` read-only. Fix upstream 64-bit decomp or manifest bugs in
  `bof3-decomp` and refresh the submodule with `make update`.
- Author commits and PRs as the repository owner only; omit `Co-authored-by` trailers.

## Runtime invariants

- **Non-blocking hot paths**: Keep disc/CD I/O, XA/ADPCM/SPU mixing, gamepad hotplug/polling, GPU
  staging/present, overlay loading, and save I/O non-blocking. Favor fast inline helpers on VRAM,
  SPU, and GTE hot paths.
- **Faithful defaults**: Keep vanilla PS1 behavior as the default; gate enhancements, debug views,
  and fast/silent test modes behind explicit settings or CLI flags.
- **Event routing order**: Pump host events once per frame on the main thread and dispatch in
  deterministic order (`System/Lifecycle -> Window -> Input -> Overlay -> Game`). Keep Dear ImGui on
  manual gamepad handles owned by `InputManager`.

## Verification

- Run automated and background executions silently with
  `SDL_VIDEO_DRIVER=offscreen SDL_AUDIO_DRIVER=dummy` so windows and host audio never leak.
- Pass `make check` cleanly before pushing or calling work done.
- When touching rendering, overlays, input, or boot/gameplay paths, capture and visually inspect
  offscreen Vulkan screenshots (`--headless --shot ...`) against a real disc image.
