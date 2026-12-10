*Breath of Fire III*, natively, version {version}. You need your own copy of the US disc
(SLUS-00422) as a `.cue`/`.bin` image or an extracted folder; no game data ships here.

## Pick a flavour

| Flavour       | Archive                       | What it is                                                                                                                         |
| ------------- | ----------------------------- | ---------------------------------------------------------------------------------------------------------------------------------- |
| **Vanilla**   | `bof3-<version>-<os>-<arch>`  | The port with its additions: in-game menu, save states, rewind, fast-forward, widescreen, filters, rebinding. `--vanilla` turns them all off. |
| **Chocolate** | `bof3-chocolate-<version>-…` | The faithful PlayStation frontend: the same game code fixed at hardware behaviour, with no optional features (`chocolate.md`).       |

Unpack the archive for your platform (Linux x64, Windows x64, macOS arm64) and run the binary with
the disc as its argument, or start it and drop the disc on its window. macOS builds need a Vulkan
loader (MoltenVK, for example from the Vulkan SDK) until it ships inside the app.

Verify a download with `sha256sum --check --ignore-missing SHA256SUMS.txt` and
`gh attestation verify <archive> --repo {repo}`.
