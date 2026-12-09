# Profiles & Feature Modules

`bof3-decomp-port` treats fidelity and enhancements as profiles of one program rather than forked
codebases, backed by a minimal proof executable (`bof3-chocolate`).

- **Faithful by default (`bof3`):** With no config file and no flags, every optional feature and
  enhancement is off (1x VRAM, nearest scaling, Console PAR `128/105`, 15-bit RGB555 with hardware
  dither, `59.826 Hz` NTSC pacing, modelled 1x/2x CD timing, no HUD, no rewind, no crash backup, no
  intro fade, no cheats). State digests match `bof3-chocolate` bit-for-bit.
- **Opt-in at run time:** Players enable enhancements individually from the overlay menu,
  `bof3.toml`, or CLI switches. `--vanilla` forces every non-baseline feature and setting off for
  that run.
- **Removable at build time:** Every feature module has a CMake option (`BOF3_FEATURE_<NAME>`,
  default `ON`) plus `BOF3_FEATURES=all|none` to toggle all of them at once. Compiling a feature out
  omits its registration, settings rows, menu rows, CLI help, generated docs, and backing libraries
  (`bof3_game_cheats`, `bof3_post_filters`, `bof3_tex_upscale`, `crash`, and `rewind`/`lz4`).
- **Minimal proof build (`bof3-chocolate`):** Standalone `<= 440`-line frontend in `src/chocolate/`
  that never links `bof3_engine`, guarded by `chocolate_symbol_check` and `chocolate_parity_test`.
- **Future refactored profile (reserved):** Features that will require a refactored game layer
  beyond the byte-matching decomp are marked by `IFeature::NeedsRefactoredGame()` and
  `SettingSpec::needs_refactored_game`. No feature uses this marker yet.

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

All builds (`bof3`, `bof3` with `BOF3_FEATURES=none`, and `bof3-chocolate`) share standard 128 KB
`.mcr` memory cards and produce identical parity digests (`ram`, `scratchpad`, `vram`, `spu_ram`,
`audio_pcm`, `display_on`) with additions off. Config files written with all features load cleanly
in stripped builds with compiled-out keys ignored and preserved on save.
