# Architecture

`bof3-decomp-port` splits the runtime into a deterministic, headless **machine** (`platform`,
`core`, `psyq`, `psx`, `machine`, `game`) and an SDL3 **frontend** (`frontend`, `engine`, `app`,
plus the minimal `chocolate` binary). All dependencies form a strictly downward DAG enforced by
`arch_rules.txt` (`ripwire . --arch=arch_rules.txt`) and `tools/ast-grep/rules/`.

## Layer graph and public surface

```mermaid
flowchart TD
    app["app (bof3)"] --> engine
    app --> game
    app --> sim
    app --> machine
    chocolate["chocolate (bof3-classic)"] --> frontend
    chocolate --> game
    chocolate --> machine
    engine --> frontend
    engine --> machine
    engine --> psx
    engine_ui["engine/ui"] --> engine
    engine_ui --> frontend
    engine_ui --> machine
    game --> machine
    game --> psx
    sim --> machine
    frontend --> psx
    frontend --> psyq
    machine --> psx
    psx --> psyq
    psx --> core
    frontend --> core
    machine --> core
    engine --> core
    core --> platform
```

Every C++ `#include` edge between layers (measured across `src/` and `tools/`):

| Layer       | Public `FILE_SET HEADERS` (count)                                                                                                | Outgoing `#include` edges                                                                                             |
| ----------- | -------------------------------------------------------------------------------------------------------------------------------- | --------------------------------------------------------------------------------------------------------------------- |
| `platform`  | `platform/platform.h` (1)                                                                                                        | OS/STL only (0 internal edges)                                                                                        |
| `core`      | `arena,bits,clock,endian,fs,hash,log,profile,raii,rewind,strings,sys_stats` (12)                                                 | `platform` (3)                                                                                                        |
| `psyq`      | clean-room C ABI headers under `src/psx/psyq/`                                                                                   | C stdlib only (0 internal edges)                                                                                      |
| `psx`       | `address_space,arena,audio,cd,cd_xa,console,disc,kernel,memcard,movie,pad_bits,psyq_ext,resampler,snapshot,spu,video,vsync` (17) | `core` (25), `psyq` (22), `platform` (3), `third_party` (1)                                                           |
| `machine`   | `game,images,machine,overlay_registry,save_codec,ui_skin` (6)                                                                    | `psx` (16), `core` (5)                                                                                                |
| `frontend`  | `audio_out,digest_log,host,pad_input,ui2d_sdl3,video_sdl3` (6)                                                                   | `core` (26), `psx` (22), `SDL3` (21), `psyq` (3), `platform` (2)                                                      |
| `sim`       | `sim/game_setup.h` (1)                                                                                                           | `core` (1), `machine` (1), `third_party` (1)                                                                          |
| `game`      | `game/game.h`, `game/save_codec.h`, `game/emi.h` (3)                                                                             | `machine` (9), `core` (5), `psx` (5), `third_party` (1)                                                               |
| `engine`    | `engine/run.h` (1)                                                                                                               | `core` (47), `machine` (26), `psx` (24), `frontend` (17), `SDL3` (12), `platform` (6), `third_party` (3)              |
| `engine/ui` | private to `bof3_engine` (0)                                                                                                     | `engine` (44), `SDL3` (38), `core` (18), `frontend` (11), `machine` (9), `psx` (7), `third_party` (4), `platform` (2) |
| `app`       | executable `bof3-enhanced` (`src/app/main.cpp`)                                                                                           | `game` (2), `engine` (1), `machine` (1), `psx` (1), `sim` (1)                                                         |
| `chocolate` | `chocolate/config.h` (1); executable `bof3-classic`                                                                            | `frontend` (6), `core` (4), `psx` (3), `machine` (2), `game` (1), `platform` (1)                                      |
| `tools`     | Python build, lint, simulation, and reference runners                                                                            | no C++ edges into `src/` (invokes `bof3-enhanced` and `bof3-classic` out-of-process)                                         |

**Game code and namespace rules:** `third_party/bof3-decomp` is read-only and compiles unmodified
with `-DTARGET_PSX=0` against `src/psx/psyq/` (`bof3_psyq_compat`). Directories map to matching C++
namespaces (`core::`, `psx::`, `frontend::`, `machine::`, `bof3::`, `sim::`, `engine::`,
`chocolate::`), enforced by `ast-grep`. Optional features register in one table
(`src/engine/features.*`) backed by one settings table (`src/engine/settings_table.cpp`), stay off
by default and under `--vanilla`, and allocate nothing while disabled.

## Five journeys

### 1. Boot to first frame

```mermaid
sequenceDiagram
    participant App as app/main.cpp
    participant Run as engine/run.cpp + session_boot.cpp
    participant Mach as machine::Machine
    participant Game as game/game.cpp
    participant Kernel as psx/kernel.cpp
    App->>Run: engine::Run(argc, argv, machine::Game)
    Run->>Run: ParseOptions -> OpenDisc(IDiscSource)
    Run->>Mach: machine::Machine::Create(disc, game, frontend::CSDL3Video)
    Mach->>Game: game.on_boot(disc, overlays) -> InstallEmiLoader
    Mach->>Kernel: psx::AttachDisc + StartGame(RunGameTrampoline)
    Run->>Run: PrepareToRun -> InitHostPlatform + RegisterAndEnableFeatures
    Run->>Mach: CApp::Tick (session_loop.cpp) -> RunVBlank
```

- **Functions crossed:** `main` -> `bof3::GameDescriptor` -> `engine::Run` -> `RunSession` ->
  `OpenDisc` (`psx::LocateDisc`, `psx::VerifyDisc`) -> `CreateOrResetMachine` ->
  `machine::Machine::Create` -> `bof3::OnBoot` (`BindDefaultArenas`, `RegisterBssSlab`,
  `RegisterResidentRegion`, `InstallEmiLoader`) -> `psx::AttachDisc` ->
  `psx::StartGame(RunGameTrampoline)` -> `PrepareToRun` (`frontend::InitHostPlatform`,
  `RegisterAndEnableFeatures`, `InstallWindowedServices`) -> `RunGame` -> `CApp::Run`
  (`bof3-classic` takes the shorter `chocolate::RunApp` -> `machine::Machine::Create` ->
  `RunPaced` path with no `engine` layer).
- **Interfaces crossed:** `psx::IDiscSource` (`CCueImage` or `CExtractedTree`), `psx::IVideo`
  (`frontend::CSDL3Video`), `machine::ISaveSlotCodec`, `machine::IUiSkinProvider`,
  `machine::ISimSetup`, `engine::IFeature`.
- **Copies:** Disc boot sectors read into `std::vector<uint8_t>` during verification; `bof3::OnBoot`
  binds static PS1 arena and BSS slabs by raw pointer (zero copy).
- **Ownership:** `RunSession` owns `std::unique_ptr<psx::IDiscSource>` and `Session` (which owns
  `std::unique_ptr<machine::Machine>`, `SessionObserver`, `SpuLogger`, and
  `frontend::DigestLogger`); `machine::Machine` owns `psx::Console`, `machine::OverlayRegistry`, and
  the `minicoro` game coroutine, and binds itself as active `Console`/`IVideo` for its lifetime.

### 2. One VBlank (`input -> machine step -> audio -> present`)

```mermaid
flowchart LR
    Poll["IInput::PollRouter / DefaultPadHost"] --> FeatIn["CFeatureRegistry::OnInputAll"]
    FeatIn --> Step["machine::Machine::RunVBlank(Pads)"]
    Step --> Fiber["psx::ResumeGame (minicoro)"]
    Fiber --> Hw["DeliverCdSectors -> RunKernelVBlank -> PumpAudioVBlank"]
    Hw --> Audio["frontend::AudioOut::PushVBlank (ring -> SDL pull thread)"]
    Audio --> Pres["frontend::PacedLoop::EndTick -> frontend::CSDL3Video::Present"]
```

- **Functions crossed:** `CApp::Tick` -> `IHost::PlanTicks` (`frontend::PollHostEvents`,
  `CSDLInput::PollRouter`, `frontend::PacedLoop::BeginTick`) -> `CApp::StepVBlanks` ->
  `IHost::PollInput` -> `features.OnInputAll` -> `features.OnVBlankAll(before)` ->
  `machine::Machine::RunVBlank` (`SetPads`, `psx::RefreshPadBuffers`, `psx::ResumeGame` -> game C
  runs to `VSync` -> `psx::YieldAtVSync`, `psx::DeliverCdSectors`, `psx::RunKernelVBlank`,
  `psx::PumpAudioVBlank`, `psx::ConsumeOneVBlank`) -> `frontend::AudioOut::PushVBlank` ->
  `ObserveVBlank` -> `features.OnVBlankAll(after)` -> `IHost::Present`
  (`frontend::PacedLoop::EndTick` -> GPU submit, `frontend::IOverlayHooks::OnPrepare`/`OnRender`,
  swapchain present) -> `IHost::AfterTick` (`OverlayController::AfterVBlank`).
- **Interfaces crossed:** `IHost` (`CWindowHost`/`CHeadlessHost`), `IInput`, `IFeature`, `IVideo`,
  `frontend::IOverlayHooks`, `frontend::IEventListener`.
- **Copies:** `PumpAudioVBlank` fills `Machine::m_audio` (`std::vector<int16_t>`, 735 stereo
  frames/VBlank); `AudioOut::PushVBlank` copies into `AudioRingResampler`'s lock-free ring, which
  the SDL audio pull thread resamples into the SDL3 audio stream.
- **Ownership:** `Machine` retains ownership of `m_audio` and exposes a non-owning `std::span` to
  `AudioOut` and `AudioRecorder`; `CSDL3Video` owns VRAM and swapchain textures on the main thread.

### 3. Overlay open and a setting change

- **Functions crossed:** Hotkey or `L3+R3` in `CSDLInput::PollRouter` ->
  `OverlayController::AfterVBlank` -> `overlay_detail::HandleHotkeys` -> `OpenMenuOnTab` ->
  `SetMode(OverlayMode::MainMenu)` (switches `IInput::SetLayer(InputLayer::Overlay)`, pauses game
  audio via `SyncEffectiveAudio`, pauses stepping via `OverlayController::IsPaused`) -> GPU frame
  invokes `COverlayBridge::OnFrame` -> `OnOverlayFrame` -> `DrawActiveOverlayLayers` ->
  `DrawSettingsTab` -> edit mutates `Settings` via `SettingSpec` setter in `settings_table.cpp` ->
  `overlay_detail::SaveCurrentSettings` -> `ApplyOverlayRuntimeSettings` -> `ApplyRuntimeSettings` +
  `OverlayConfig::on_settings_changed` (`features.OnSettingsAll`, `SyncMemCardSelection`) +
  debounced `SaveSettings` (`bof3.toml`).
- **Interfaces crossed:** `IInput`, `IOverlayHooks`, `IEventListener`, `IFeature`, `IUiSkinProvider`
  (lazy `FIRST.EMI` skin bake on first open).
- **Copies:** `SaveSettings` serializes `Settings` to a TOML string and writes atomically via
  `core::WriteFileAtomic`; `Canvas` batches 2D quads into `Ui2dBatcher` vertex/index buffers
  uploaded each frame during `OnPrepare`.
- **Ownership:** `Session` owns the authoritative `Settings` struct; `OverlayState` holds a
  non-owning pointer (`cfg.settings`) and notifies `Session` through `on_settings_changed`.

### 4. Snapshot, restore, and rewind

```mermaid
flowchart LR
    MachSnap["Machine::SnapshotToArena"] --> Writer["psx::SnapshotWriter (META,IMGS,RAM,RESD,VRAM,GPU,SPU,SND,CD,MCRD,KRNL)"]
    Writer --> Save["AttachSlotMeta -> WriteSnapshotBytes -> DiskWorker"]
    Writer --> Rewind["core::RewindBuffer::Push (LZ4 keyframe + XOR-RLE delta)"]
    Save --> Restore["Machine::Restore -> Validate -> RestoreResident + Overlays + Hardware"]
    Rewind --> Restore
```

- **Functions crossed:** `Machine::Snapshot` / `Machine::SnapshotToArena` -> `CanSnapshot` ->
  `AddMachineSnapshotChunks` (`OverlayRegistry::SerializeImagesChunk`,
  `MemoryArenas::CaptureSnapshot`, `CaptureResidentStateInto` with guest-pointer packing,
  `AppendHardwareChunksTo`: `IVideo::CaptureSnapshot` GPU VRAM readback, `CaptureSpuSnapshot`,
  `CaptureSndSnapshot`, `CaptureCdSnapshot`, `Console::CaptureMemCardSnapshot`,
  `CaptureVSyncSnapshot`). For disk saves: `AttachSlotMeta` -> `WriteSnapshotBytes` ->
  `DiskWorker::EnqueueAtomicWrite`. For rewind: `overlay_detail::MaybeCaptureRewindSnapshot` ->
  `core::RewindBuffer::Push` (`CLZ4DeltaCodec` keyframe/delta). Restore reverses the path via
  `Machine::Restore` (`SnapshotReader::Open`, full validation before mutation,
  `RestoreResidentStateFrom`, `RestoreInstalledImages`, `RestoreHardwareChunks`,
  `m_overlays.NotifyChanged`).
- **Interfaces crossed:** `IVideo`, `core::Arena` (`SharedScratchArena` via `ScratchLease`).
- **Copies:** Each subsystem serializes into a reusable `scratch` vector then appends into the
  scratch arena (`SnapshotWriter` in-place); `DiskWorker` receives a moved `std::vector<uint8_t>`;
  `RewindBuffer` compresses into bounded GOP ring buffers (32 MiB cap).
- **Ownership:** `SharedScratchArena` owns transient capture storage for the `ArenaScope`;
  `WriteSnapshotBytes` transfers byte-vector ownership to `DiskWorker`'s queue for background atomic
  rename; `RewindBuffer` owns all compressed GOPs.

### 5. Image (EMI) load

- **Functions crossed:** Game C calls PsyQ CD APIs -> `psx::CdDrive` (`src/psx/cd.cpp`) reads
  sectors from `IDiscSource` (`CCueImage`/`CExtractedTree`) into PS1 arena RAM (`psx::MemoryArenas`)
  -> game's EMI loader calls C hook `Port_ActivateOverlay(load_arg, first_word, bytes_left)` ->
  `bof3::EmiLoader::OnLoadEntry` -> on step 0: `ForgetClamped`
  (`OverlayRegistry::ForgetOverlapping`)
  - `OverlayRegistry::Find(load_arg, first_word)` + `SetPendingTransferImage` (blocks snapshots
    mid-transfer); on final sector (`bytes_left <= 2048`): `OverlayRegistry::Activate` (resets
    overlay mutable state, binds native function dispatch table) -> `OverlayRegistry::NotifyChanged`
    -> `OnSessionImagesChanged` (`SessionObserver::OnImagesChanged`, `battle_ff`, `auto_save_area`).
- **Interfaces crossed:** `psx::IDiscSource`, `psx::IEventSink` (CD interrupt to `EventKernel`),
  `OverlayRegistry::OnChangeFn` (with `void* user`).
- **Copies:** Disc sectors copy once from `IDiscSource::ReadSector` into the PS1 arena destination
  address; overlay code itself is already compiled natively into the binary (zero code copying) and
  only mutable data regions are copied from `OverlayRegistry::m_initial_mutable` on activation.
- **Ownership:** `bof3::generated::kProgramImages` owns static image descriptors; `OverlayRegistry`
  (owned by `Machine`) owns the installed-image list and initial mutable-data snapshots.
