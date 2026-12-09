#!/usr/bin/env bash
set -euo pipefail

if [ "$#" -lt 1 ]; then
    echo "Usage: $0 ARCHIVE_OR_DIR [DISC_PATH]" >&2
    exit 2
fi

PKG_PATH="$1"
DISC_PATH="${2:-${BOF3_DISC:-}}"

STAGE_DIR="$(mktemp -d "${TMPDIR:-/tmp}/bof3-verify-XXXXXX")"
cleanup() {
    rm -rf "$STAGE_DIR"
}
trap cleanup EXIT

if [ -d "$PKG_PATH" ]; then
    ROOT_DIR="$PKG_PATH"
elif [[ "$PKG_PATH" == *.tar.gz || "$PKG_PATH" == *.tgz ]]; then
    tar -xzf "$PKG_PATH" -C "$STAGE_DIR"
    ROOT_DIR="$(find "$STAGE_DIR" -mindepth 1 -maxdepth 1 -type d | head -n 1)"
    [ -n "$ROOT_DIR" ] || ROOT_DIR="$STAGE_DIR"
elif [[ "$PKG_PATH" == *.zip ]]; then
    unzip -q "$PKG_PATH" -d "$STAGE_DIR"
    ROOT_DIR="$(find "$STAGE_DIR" -mindepth 1 -maxdepth 1 -type d | head -n 1)"
    [ -n "$ROOT_DIR" ] || ROOT_DIR="$STAGE_DIR"
else
    echo "Unsupported package path: $PKG_PATH" >&2
    exit 2
fi

for req in bof3 README.md NOTICE; do
    if [ ! -e "$ROOT_DIR/$req" ]; then
        echo "Missing required file in package: $req" >&2
        exit 1
    fi
done

if [ ! -x "$ROOT_DIR/bof3" ]; then
    echo "Packaged binary is not executable: $ROOT_DIR/bof3" >&2
    exit 1
fi

DISC_HITS="$(find "$ROOT_DIR" \( -iname 'SLUS_004.22' -o -iname 'SYSTEM.CNF' -o -iname '*.cue' -o -iname '*.bin' -o -iname '*.iso' -o -path '*/BIN/*' \))"
if [ -n "$DISC_HITS" ]; then
    echo "Forbidden disc data found in package:" >&2
    echo "$DISC_HITS" >&2
    exit 1
fi

if ! grep -q "stb" "$ROOT_DIR/NOTICE"; then
    echo "NOTICE is missing third-party attributions (e.g. stb)" >&2
    exit 1
fi

WORK_DIR="$STAGE_DIR/clean-run"
mkdir -p "$WORK_DIR"
(
    cd "$WORK_DIR"
    "$ROOT_DIR/bof3" --version
    "$ROOT_DIR/bof3" --help >/dev/null
    if [ -n "$DISC_PATH" ]; then
        SDL_VIDEO_DRIVER=offscreen \
        SDL_AUDIO_DRIVER=dummy \
        "$ROOT_DIR/bof3" "$DISC_PATH" --headless --mute-audio --until image:emi/etc/game/01 --out "$WORK_DIR/out"
    fi
)
