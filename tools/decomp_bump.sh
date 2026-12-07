#!/usr/bin/env bash
# Follows the decomp: pins decomp.rev to the checkout's HEAD (which must be the public main),
# rebuilds, runs the gate and a short soak, then commits and opens a PR with the shims that are
# no longer needed removed. On red it logs the failing unit and exits 1 without committing.
#   BOF3_DISC=<.cue> tools/decomp_bump.sh <decomp dir> [fixes log]
set -uo pipefail
cd "$(dirname "$0")/.."
decomp=${1:?decomp checkout}
log=${2:-$HOME/.cache/bof3-swarm/port-1206/DECOMP-FIXES.md}
: "${BOF3_DISC:?set BOF3_DISC to the .cue}"
build=${BUILD_DIR:-build/meson}
sha=$(git -C "$decomp" rev-parse HEAD)
git -C "$decomp" fetch -q origin main || exit 1
git -C "$decomp" merge-base --is-ancestor "$sha" origin/main || { echo "decomp-bump: $sha is not on the public main"; exit 1; }
[ "$sha" != "$(cat decomp.rev)" ] || { echo "decomp-bump: already at ${sha:0:10}"; exit 0; }

red() {
    mkdir -p "$(dirname "$log")"
    printf '\n## port follows decomp %s: %s\n\n```\n%s\n```\nClass: %s\n' "${sha:0:10}" "$1" "$2" "$3" >>"$log"
    git checkout -q -- decomp.rev src/game/unit_fixes.toml
    echo "decomp-bump: red: $1"; exit 1
}

git switch -q -c "build/follow-decomp-${sha:0:10}" || exit 1
echo "$sha" >decomp.rev
if ! out=$(BOF3_DECOMP_DIR=$decomp ninja -C "$build" -k 0 2>&1); then
    shim=$(python3 tools/shim_units.py --build "$build" 2>&1)
    class=BACKPORT
    case $shim in *"0 left"*) class=PORT-ONLY ;; esac
    red "the build fails" "$(printf '%s\n%s' "$(echo "$out" | grep -m5 'FAILED')" "$shim")" "$class"
fi
python3 tools/shim_units.py --build "$build" --unused | grep -v '^shim_units:' >build/unused-shims.txt
make check BOF3_DECOMP_DIR="$decomp" >build/bump-check.log 2>&1 ||
    red "make check fails" "$(grep -m8 'FAIL\|error' build/bump-check.log)" BACKPORT
for seed in 1001 1002; do
    "$build/src/app/bof3" --disc "$BOF3_DISC" --headless --out "build/observe/bump-$seed" --seed "$seed" --frames 3000 >"build/observe/bump-$seed.log" 2>&1 ||
        red "soak seed $seed fails" "$(tail -3 build/observe/bump-$seed.log)" BACKPORT
done
if [ -s build/unused-shims.txt ]; then
    echo "decomp-bump: shims no longer needed:"; cat build/unused-shims.txt
    python3 tools/shim_units.py --build "$build" --drop build/unused-shims.txt
fi
git add decomp.rev src/game/unit_fixes.toml
git -c user.name='Raúl Correia' -c user.email=19838093+raulcorreia7@users.noreply.github.com commit -qm "build: follow decomp ${sha:0:10}" || exit 1
git push -q origin HEAD || exit 1
gh pr create --base main --title "build: follow decomp ${sha:0:10}" --body "## What

Pins decomp.rev to ${sha:0:10}; drops the shims the build no longer needs ($(wc -l <build/unused-shims.txt)).

## Why

The port follows the decomp's public main.

## Checks

make check with the slice, soak seeds 1001 and 1002 at 3000 frames." >/dev/null && gh pr merge --auto --rebase
