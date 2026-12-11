# Releasing

A release is a `vX.Y.Z` tag on `main`. The [release workflow](../.github/workflows/release.yml)
builds both flavours on Linux x64, Windows x64 and macOS arm64, verifies each archive, and publishes
a GitHub Release with the changelog section, a download table, `SHA256SUMS.txt`, and build
provenance attestations.

## Flavours

| Flavour   | Binary           | Archive                                  | What it is                                                                           |
| --------- | ---------------- | ---------------------------------------- | ------------------------------------------------------------------------------------ |
| Enhanced  | `bof3-enhanced`           | `bof3-enhanced-X.Y.Z-<os>-<arch>.<ext>`           | The port with its optional additions; `--vanilla` runs it without them.              |
| Classic   | `bof3-classic` | `bof3-classic-X.Y.Z-<os>-<arch>.<ext>` | The faithful PS1 frontend with no optional behaviour ([chocolate.md](chocolate.md)). |

Archives are `.tar.gz` on Linux and macOS and `.zip` on Windows. None contains game data;
`tools/verify-release.sh` fails a package that does, or one whose Windows binary needs MinGW DLLs.

## Tools

The release targets wrap two pinned tools that `uvx` fetches on first use:
[git-cliff](https://git-cliff.org) reads conventional commits (`cliff.toml`), and
[python-kacl](https://github.com/mschmieder/python-kacl) checks and cuts the Keep a Changelog file
(`.kacl.yml`).

| Command                            | What it does                                                                      |
| ---------------------------------- | --------------------------------------------------------------------------------- |
| `make changelog [SINCE=ref]`       | Drafts bullets from conventional commits since the last tag (git-cliff).          |
| `make release-check [TAG=vX.Y.Z]`  | Validates `CHANGELOG.md`; with `TAG`, also the CMake version and the section.     |
| `make release-prepare [VERSION=…]` | Moves `[Unreleased]` under `[X.Y.Z] - date`, fixes links, sets the CMake version. |
| `make release-notes [VERSION=…]`   | Prints the changelog section for a version (default `unreleased`).                |
| `make package [FLAVOR=…]`          | Builds and packages `all`, `vanilla` or `chocolate` locally (CPack).              |

Without `VERSION`, `release-prepare` takes git-cliff's suggestion: `feat` bumps the minor version,
`fix` the patch, and before 1.0 a breaking change also bumps the minor.

## Checklist

1. On a branch, curate `[Unreleased]` in `CHANGELOG.md`: run `make changelog`, then rewrite what a
   player would notice in the player's words. Build, test and documentation changes get no line.

1. Run `make release-prepare VERSION=X.Y.Z` (omit `VERSION` to take the suggested one) and
   `make check`. Commit as `chore(release): vX.Y.Z` and merge the pull request.

1. Tag the merge commit and push the tag:

   ```sh
   git tag -a vX.Y.Z -m "bof3 X.Y.Z"
   git push origin vX.Y.Z
   ```

1. Watch the `release` workflow. Its `publish` job runs in the `release` environment, so add
   required reviewers there if a person must approve each release.

A release candidate is a tag such as `vX.Y.Z-rc.1` on a tree whose CMake version is already `X.Y.Z`.
It is published as a pre-release, and its notes fall back to `[Unreleased]` until the `[X.Y.Z]`
section exists.

## Dry runs

A manual run (`workflow_dispatch`, `publish_draft: false` by default) builds, packages, and verifies
every archive without publishing anything. Tagging `vX.Y.Z` stages a **draft** GitHub Release for
final review before publishing. The dry-run archives stay on the workflow run as artifacts for a
week.
