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

PKG_BASENAME="$(basename "$PKG_PATH")"
IS_CLASSIC=0
EXE=""
if [ -e "$ROOT_DIR/bof3-enhanced.exe" ] || [ -e "$ROOT_DIR/bof3-classic.exe" ]; then
    EXE=".exe"
fi
if [[ "$PKG_BASENAME" == bof3-classic* || ( ! -e "$ROOT_DIR/bof3-enhanced$EXE" && -e "$ROOT_DIR/bof3-classic$EXE" ) ]]; then
    IS_CLASSIC=1
fi

if [ "$IS_CLASSIC" -eq 1 ]; then
    BIN_NAME="bof3-classic$EXE"
    REQUIRED_FILES=("$BIN_NAME" chocolate.md)
else
    BIN_NAME="bof3-enhanced$EXE"
    REQUIRED_FILES=("$BIN_NAME" README.md NOTICE)
fi

for req in "${REQUIRED_FILES[@]}"; do
    if [ ! -e "$ROOT_DIR/$req" ]; then
        echo "Missing required file in package: $req" >&2
        exit 1
    fi
done

if [ ! -x "$ROOT_DIR/$BIN_NAME" ]; then
    echo "Packaged binary is not executable: $ROOT_DIR/$BIN_NAME" >&2
    exit 1
fi

DISC_HITS="$(find "$ROOT_DIR" \( -iname 'SLUS_004.22' -o -iname 'SYSTEM.CNF' -o -iname '*.cue' -o -iname '*.bin' -o -iname '*.iso' -o -path '*/BIN/*' \))"
if [ -n "$DISC_HITS" ]; then
    echo "Forbidden disc data found in package:" >&2
    echo "$DISC_HITS" >&2
    exit 1
fi

if [ "$IS_CLASSIC" -eq 0 ] && ! grep -q "stb" "$ROOT_DIR/NOTICE"; then
    echo "NOTICE is missing third-party attributions (e.g. stb)" >&2
    exit 1
fi

# A Windows build must not need MinGW runtime DLLs that a player's machine does not have.
if [ -n "$EXE" ] && command -v objdump >/dev/null 2>&1; then
    FOREIGN_DLLS="$(objdump -p "$ROOT_DIR/$BIN_NAME" | sed -n 's/^[[:space:]]*DLL Name: //p' |
        grep -iE '^(lib(stdc\+\+|gcc_s|winpthread)|libssp|SDL3)[^ ]*\.dll$' || true)"
    if [ -n "$FOREIGN_DLLS" ]; then
        echo "$BIN_NAME depends on DLLs that are not shipped:" >&2
        echo "$FOREIGN_DLLS" >&2
        exit 1
    fi
fi

WORK_DIR="$STAGE_DIR/clean-run"
mkdir -p "$WORK_DIR"
(
    cd "$WORK_DIR"
    "$ROOT_DIR/$BIN_NAME" --version
    "$ROOT_DIR/$BIN_NAME" --help >/dev/null
    if [ -n "$DISC_PATH" ]; then
        if [ "$IS_CLASSIC" -eq 1 ]; then
            rc=0
            SDL_VIDEO_DRIVER=offscreen \
            SDL_AUDIO_DRIVER=dummy \
            timeout 2s "$ROOT_DIR/$BIN_NAME" "$DISC_PATH" >/dev/null 2>&1 || rc=$?
            if [ "$rc" -ne 0 ] && [ "$rc" -ne 124 ]; then
                echo "$BIN_NAME exited unexpectedly with status $rc" >&2
                exit "$rc"
            fi
        else
            SDL_VIDEO_DRIVER=offscreen \
            SDL_AUDIO_DRIVER=dummy \
            "$ROOT_DIR/$BIN_NAME" "$DISC_PATH" --headless --mute-audio --until image:emi/etc/game/01 --out "$WORK_DIR/out"
        fi
    fi
)
