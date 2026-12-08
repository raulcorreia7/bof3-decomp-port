#!/usr/bin/env bash
# Headless soak: runs the game from boot for FRAMES frames with random pad input, one seed after
# another. Each run leaves build/observe/soak/seed-N/ (report.json, log, shots); clean runs are
# removed, and every other run's status and reason go to build/observe/soak/failures.tsv.
#   tools/soak.sh DISC [FIRST_SEED] [FRAMES]
set -u
disc=$1
seed=${2:-1}
frames=${3:-6000}
build=${BUILD_DIR:-build/linux-i686}
out=build/observe/soak
mkdir -p "$out"
while :; do
    run="$out/seed-$seed"
    "$build/src/game/bof3" --disc "$disc" --headless --out "$run" --seed "$seed" --frames "$frames"
    status=$?
    if [ "$status" -eq 0 ]; then
        rm -rf "$run"
    else
        reason=$(python3 -c 'import json,sys; print(json.load(open(sys.argv[1]))["reason"])' \
            "$run/report.json" 2>/dev/null)
        printf '%s\t%s\t%s\n' "$seed" "$status" "${reason:-no report}" >>"$out/failures.tsv"
    fi
    seed=$((seed + 1))
done
