#!/usr/bin/env bash
# Runs the game from source on the user's disc and checks how far it gets. Both launch
# forms: the disc image ($BOF3_DISC, a .cue) and, when $BOF3_TREE is set, the extracted
# disc folder. Exit status 0 when every step that is expected to work does.
set -uo pipefail
cd "$(dirname "$0")/.." || exit 1
build=${BUILD_DIR:-build/linux-x64}
exe=$(realpath "$build/bof3")
: "${BOF3_DISC:?set BOF3_DISC to your Breath of Fire III (USA) .cue}"
export SDL_VIDEO_DRIVER=${SDL_VIDEO_DRIVER:-offscreen}

ninja -C "$build" || exit 1

echo "== no disc: the first-run message"
empty=$(mktemp -d)
(cd "$empty" && XDG_DATA_HOME="$empty" "$exe" >/dev/null 2>&1)
status=$?
rm -rf "$empty"
[ $status -eq 2 ] || { echo "FAIL: expected exit 2 without a disc, got $status"; exit 1; }

# Boots through the logo movie to the title (1920 frames) and checks the frame against the interpreter's.
boot() {
    local name=$1; shift
    echo "== $name: boot through the overlays to the title screen"
    timeout 180 "$exe" "$@" --dump-vram 1920 "$build/$name.ppm" >"$build/$name.log" 2>&1
    grep -v 'DEBUG\|ResetGraph' "$build/$name.log" | tail -n 6
    if grep -q "the game called\|memory fault" "$build/$name.log"; then
        echo "FAIL: a call or access the port cannot serve"; return 1
    fi
    grep -q "VRAM image" "$build/$name.log" || { echo "FAIL: did not reach frame 1920"; return 1; }
    [ -n "${ref:-}" ] || { echo "SKIP: no reference (cargo not found)"; return 0; }
    python3 tools/gen.py compare "$build/$name.ppm" "$ref" --rect 320,0,704,512 --min 1.0 &&
        python3 tools/gen.py compare "$build/$name.ppm" "$ref" --rect 0,0,320,240 --min 0.98 &&
        python3 tools/gen.py compare "$build/$name.ppm" "$ref" --rect 0,240,320,240 --min 0.98 ||
        { echo "FAIL: the title differs from the interpreter's"; return 1; }
    echo "OK: $name: the title screen matches the interpreter's at 5-bit precision"
}

ref=
if command -v cargo >/dev/null; then
    cargo build -q --release --manifest-path tools/reference/Cargo.toml --target-dir build/reference || exit 1
    ref=build/reference/title_1920.ppm
    [ -f "$ref" ] || build/reference/release/bof3-reference "$BOF3_DISC" 1920 "$ref" || exit 1
fi

echo "== boot: the title program installs by frame 550 (515 vanilla, 473 fast)"
timeout 60 "$exe" --headless --frames 550 --until image:emi/etc/game/01 --log-file "$build/boot.log" --out "$build/boot" --disc "$BOF3_DISC" >/dev/null 2>&1 ||
    { echo "FAIL: the logo to title transition takes longer"; tail -n 3 "$build/boot.log"; exit 1; }
echo "OK: boot"

boot cue "$BOF3_DISC" || exit 1
if [ -n "${BOF3_TREE:-}" ]; then
    boot tree --disc "$BOF3_TREE" || exit 1
else
    echo "SKIP: extracted folder (set BOF3_TREE)"
fi

echo "== log: a normal start at Info reads as the golden file and is silent after ready"
timeout 180 "$exe" --headless --frames 600 --log-file "$build/quiet.log" --out "$build/quiet" --disc "$BOF3_DISC" >/dev/null 2>&1
sed -E 's/^[0-9:.]{12}  //; s/disc image .*\.cue/disc image PATH/; s/driver [a-z0-9_]+/driver NAME/; s/[0-9]+(\.[0-9]+)?/N/g' "$build/quiet.log" |
    diff - tests/golden/start.log || { echo "FAIL: the Info lines of a start changed"; exit 1; }
late=$(awk '/ ready in /{r=1;next} /frames reached/{r=0} r' "$build/quiet.log" | wc -l)
[ "$late" -eq 0 ] || { echo "FAIL: $late log lines after ready"; exit 1; }
echo "OK: log"
