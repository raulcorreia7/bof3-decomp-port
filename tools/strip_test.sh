#!/usr/bin/env bash
set -uo pipefail
cd "$(dirname "$0")/.."
build=${BUILD_DIR:-build/meson}
frame=${STRIP_FRAME:-900}
: "${BOF3_TREE:?set BOF3_TREE to your extracted disc folder}"
export SDL_VIDEO_DRIVER=${SDL_VIDEO_DRIVER:-offscreen}

out="$build/strip"
mkdir -p "$out"
python3 tools/strip_code.py --gen "$build/src/game" --tree "$BOF3_TREE" --out "$out/tree" || exit 1

for side in real stripped; do
    disc=$BOF3_TREE
    [ "$side" = stripped ] && disc="$out/tree"
    timeout -s KILL 180 "$build/src/app/bof3" --disc "$disc" --dump-vram "$frame" "$out/$side.ppm" \
        >"$out/$side.log" 2>&1
    grep -q "VRAM .* written" "$out/$side.log" ||
        { echo "FAIL: $side did not reach frame $frame"; tail -n 3 "$out/$side.log"; exit 1; }
done

python3 tools/compare_vram.py "$out/real.ppm" "$out/stripped.ppm" --min 1.0 ||
    { echo "FAIL: the stripped disc renders differently"; exit 1; }
echo "OK: frame $frame matches with every program image's code bytes zeroed"
