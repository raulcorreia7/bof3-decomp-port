# Classic Speedrun

Strict mode runs the exact retail PS1 executable and EMI overlays, not the native port. The portable
C build may behave identically but cannot be byte-matching MIPS. No Enhanced or Reborn game binary
is eligible.

Use the untouched
[matching decomp branch](https://github.com/raulcorreia7/bof3-decomp/tree/bof3-classic-speedrun).
Prepare its original compiler, PsyQ and user-owned disc as in the decomp README.

```sh
python3 tools/speedrun.py --decomp /path/to/matching-decomp
python3 tools/speedrun.py --disc-dir /path/to/retail-cue-bin
```

The first command requires the approved clean commit, checks all 428 images, reconstructs the disc,
and verifies the CUE and both raw tracks. The second verifies the same exact retail media directly.
Both fail closed. Only NTSC-U SLUS-00422 is supported until additional verified manifests exist.

Run the verified media on original hardware or a community-approved emulator with stock clock,
input, video, audio and CD timing. No cheats, turbo, rewinds, save states, patches, runtime hooks,
replacement EMI, VFS overrides, frame stepping, fast loading or scripted inputs. Original in-game
saves and legal retail glitches follow the category rules. This branch does not link the host
overlay or add anything to game memory.

For manual timing, pass `--timer /path/to/LiveSplit.exe` (or launch a separate timer manually). The
command starts the external executable only after verification. Use
[LiveSplit](https://livesplit.org/) and the community's
[split resources](https://www.speedrun.com/bof3/resources). Timing and recording are external; there
is no memory-writing, game input or pause channel. A future autosplitter must read only approved
emulator memory or capture output, validate the exact revision and rules, and never modify the
guest.

This is media provenance, not runtime attestation: the verifier does not control or inspect emulator
settings, hardware, controller firmware, later file modifications or leaderboard policy. Native
Classic remains unverified for competitive submission. Confirm rules with the
[BOF3 moderators](https://www.speedrun.com/bof3) before submitting.
