# Profiles & Feature Modules

`bof3-decomp-port` treats fidelity and enhancements as profiles of one program rather than forked
codebases, backed by a minimal proof executable (`bof3-classic`).

- **Faithful by default (`bof3-enhanced`):** With no config file and no flags, every optional
  feature and enhancement is off (1x VRAM, nearest scaling, Console PAR `128/105`, 15-bit RGB555
  with hardware dither, `59.826 Hz` NTSC pacing, modelled 1x/2x CD timing, no HUD, no rewind, no
  crash backup, no intro fade, no cheats). State digests match `bof3-classic` bit-for-bit.
- **Opt-in at run time:** Players enable enhancements individually from the overlay menu,
  `bof3.toml`, or CLI switches. `--vanilla` forces every non-baseline feature and setting off for
  that run.
- **Removable at build time:** Every feature module has a CMake option (`BOF3_FEATURE_<NAME>`,
  default `ON`) plus `BOF3_FEATURES=all|none` to toggle all of them at once. Compiling a feature out
  omits its registration, settings rows, menu rows, CLI help, generated docs, and backing libraries
  (`bof3_game_cheats`, `bof3_post_filters`, `bof3_tex_upscale`, `crash`, and `rewind`/`lz4`).
- **Minimal proof build (`bof3-classic`):** Standalone `<= 440`-line frontend in `src/chocolate/`
  that never links `bof3_engine`, guarded by `chocolate_symbol_check` and `chocolate_parity_test`.
- **Future refactored profile (reserved):** Features that will require a refactored game layer
  beyond the byte-matching decomp are marked by `IFeature::NeedsRefactoredGame()` and
  `SettingSpec::needs_refactored_game`. No feature uses this marker yet.

## Edition and platform contract

The product names are **bof3-classic**, **bof3-enhanced** and **bof3-reborn**. The matching
`bof3-decomp` repository remains the independent preservation authority. Edition, platform, compiler
and feature availability are independent build dimensions.

| Edition       | Game implementation                                    | PS1                                      | Native PC / other targets                                           |
| ------------- | ------------------------------------------------------ | ---------------------------------------- | ------------------------------------------------------------------- |
| bof3-classic  | Matching C89 source, faithful behavior                 | Existing matching build                  | Existing minimal host frontend                                      |
| bof3-enhanced | Same baseline with explicit portable enhancements      | Planned adapted, non-matching MIPS build | Existing feature-selectable host application; more backends planned |
| bof3-reborn   | Refactored native engine and open extension interfaces | Not required; only if feasible           | Planned native engine                                               |

Current CMake build entry points: `bof3-classic`, `bof3-enhanced`, and `bof3-classic-psx`. These are
the actual executable targets and filenames; the PS1 entry point builds the verified original
images. Reborn is not a buildable target yet.

### Enhanced on constrained consoles

The Enhanced edition must not depend conceptually on SDL, a desktop OS, a C++23 compiler, threads,
dynamic loading, or a filesystem. Its portable game changes and hook contracts must be buildable
using the selected target compiler. The existing C++23 host runtime is one implementation, not a
required dependency for original hardware.

- Keep matching decomp flags, compiler, char signedness, and source unchanged.
- Create a separate non-matching PS1 configuration with its own link maps and overlay budgets. Do
  not alias Enhanced PS1 to the matching Classic target.
- Declare capabilities per backend (input, graphics, audio, storage, clock, networking, memory
  budget and scripting). Resolve requested features against those capabilities before compiling.
  Explicit unsupported requests fail with a useful configuration error; default optional features
  may be omitted.
- Place portable game extensions behind narrow C-compatible boundaries; platform adapters implement
  services. Use static hooks on constrained targets and optional runtime hooks on capable targets.
- Reuse the retail loader and PsyQ on PS1 unless a verified replacement is needed. Host-native code
  is not an executable PS1 EMI payload. Platform-compiled overlays must obey that target's ABI,
  relocation, memory and cache rules.
- Keep shared simulation, content identity and behavioral tests independent of renderer, host pacing
  and network services. No host dependency enters matching PS1 builds.

Implementation gates: (1) native edition targets and existing tests; (2) feature capability matrix
and unsupported-feature configure tests; (3) separate Enhanced PS1 toolchain/build with all
enhancements off and boot validation; (4) enable a small portable feature and verify overlay size,
memory, behavior and real hardware/emulator operation; (5) add other platforms individually. Do not
advertise a platform as supported before its build and runtime gates pass.

### Reborn

Reborn is a distinct game implementation, not merely a feature preset. Reuse platform services,
content tooling, semantic fixtures and suitable libraries. Remove fixed PS1 addresses and limits as
gameplay systems are migrated. Keep original assets user-supplied and extension contracts versioned.

## Feature modules

<!-- BEGIN GENERATED:tiers -->

| feature             | cmake option                       | default | vanilla    |
| ------------------- | ---------------------------------- | ------- | ---------- |
| hud                 | `BOF3_FEATURE_HUD`                 | Off     | Diagnostic |
| input_display       | `BOF3_FEATURE_INPUT_DISPLAY`       | Off     | Disabled   |
| screenshot          | `BOF3_FEATURE_SCREENSHOT`          | Off     | Diagnostic |
| crash_recorder      | `BOF3_FEATURE_CRASH_RECORDER`      | Off     | Diagnostic |
| rewind              | `BOF3_FEATURE_REWIND`              | Off     | Disabled   |
| fast_forward        | `BOF3_FEATURE_FAST_FORWARD`        | Off     | Disabled   |
| battle_fast_forward | `BOF3_FEATURE_BATTLE_FAST_FORWARD` | Off     | Disabled   |
| crash_backup        | `BOF3_FEATURE_CRASH_BACKUP`        | Off     | Disabled   |
| auto_save_area      | `BOF3_FEATURE_AUTO_SAVE_AREA`      | Off     | Disabled   |
| widescreen          | `BOF3_FEATURE_WIDESCREEN`          | Off     | Disabled   |
| video_filters       | `BOF3_FEATURE_VIDEO_FILTERS`       | Off     | Disabled   |
| texture_scale       | `BOF3_FEATURE_TEXTURE_SCALE`       | Off     | Disabled   |
| audio_filters       | `BOF3_FEATURE_AUDIO_FILTERS`       | Off     | Disabled   |
| skip_logo           | `BOF3_FEATURE_SKIP_LOGO`           | Off     | Disabled   |
| fast_cd_load        | `BOF3_FEATURE_FAST_CD_LOAD`        | Off     | Disabled   |
| fast_story          | `BOF3_FEATURE_FAST_STORY`          | Off     | Disabled   |
| cheats              | `BOF3_FEATURE_CHEATS`              | Off     | Disabled   |

<!-- END GENERATED:tiers -->

## Compatibility rule

All builds (`bof3-enhanced`, `bof3-enhanced` with `BOF3_FEATURES=none`, and `bof3-classic`) share
standard 128 KB `.mcr` memory cards and produce identical parity digests (`ram`, `scratchpad`,
`vram`, `spu_ram`, `audio_pcm`, `display_on`) with additions off. Config files written with all
features load cleanly in stripped builds with compiled-out keys ignored and preserved on save.
