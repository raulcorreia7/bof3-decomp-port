#!/usr/bin/env bash
set -euo pipefail

if [ "$#" -lt 1 ]; then
    echo "Usage: $0 <path-to-bof3_lower>" >&2
    exit 2
fi

LOWER="$1"
SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
TOOL_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
PORT_ROOT="$(cd "$TOOL_ROOT/../.." && pwd)"
RT_INC="$TOOL_ROOT/include"
FIXTURES="$SCRIPT_DIR/fixtures"
WORK="$(mktemp -d "${TMPDIR:-/tmp}/bof3_lower_test.XXXXXX")"
trap 'rm -rf "$WORK"' EXIT

echo "=== 1. Lowering unit-test fixtures ==="
"$LOWER" --verbose -o "$WORK/test_lp64.c" "$FIXTURES/test_lp64.c"
"$LOWER" --verbose -o "$WORK/test_ram_ptrs.c" "$FIXTURES/test_ram_ptrs.c"
"$LOWER" --verbose -o "$WORK/test_self_sp.c" "$FIXTURES/test_self_sp.c"
"$LOWER" --verbose -o "$WORK/test_unaligned.c" "$FIXTURES/test_unaligned.c"
"$LOWER" --verbose \
    --overlay test_ov \
    --symbols "$FIXTURES/test_overlay.syms" \
    --emit-globals "$WORK/psx_globals.h" \
    -o "$WORK/test_overlay.c" \
    "$FIXTURES/test_overlay.c"
"$LOWER" --verbose \
    --config "$FIXTURES/test_rules.toml" \
    --require-all-rules \
    -o "$WORK/test_rules.c" \
    "$FIXTURES/test_rules.c"

echo "=== 2. Verifying emitted psx_globals.h & overlay prefixes ==="
grep -q "ov_test_ov__Ov_RunEntry" "$WORK/test_overlay.c"
grep -q "Resident_Helper" "$WORK/test_overlay.c"
! grep -q "ov_test_ov__Resident_Helper" "$WORK/test_overlay.c"
grep -q "#define ov_test_ov__g_OvCounter" "$WORK/psx_globals.h"
grep -q "0x80140100u" "$WORK/psx_globals.h"
grep -q "#define ov_test_ov__s_OvTable" "$WORK/psx_globals.h"
grep -q "0x80140200u" "$WORK/psx_globals.h"
! grep -q "s_OvConstWeights" "$WORK/psx_globals.h"
grep -q "bof3_resolve_fn" "$WORK/test_overlay.c"
grep -q "BOF3_NO_ASAN" "$WORK/test_rules.c"

echo "=== 3. Verifying 0-match declarative rule fails loudly ==="
if "$LOWER" --config "$FIXTURES/test_rules_zero_match.toml" \
        -o "$WORK/should_fail.c" "$FIXTURES/test_rules.c" 2>"$WORK/zero_err.txt"; then
    echo "ERROR: expected bof3_lower to fail on 0-match TOML rule!" >&2
    exit 1
fi
grep -q "matched 0 AST nodes" "$WORK/zero_err.txt"
echo "PASS zero_match_rule_rejection"

echo "=== 4. Compiling & executing lowered 64-bit C99 unit tests under ASan + UBSan ==="
clang -m64 -std=c99 -O1 -g \
    -fsanitize=address,undefined -fno-sanitize-recover=all \
    -Wall -Wextra -Wno-unused-function -Wno-unused-parameter -Wno-int-conversion \
    -I"$RT_INC" -I"$WORK" \
    "$SCRIPT_DIR/mock_runtime.c" \
    "$SCRIPT_DIR/test_runner.c" \
    "$WORK/test_lp64.c" \
    "$WORK/test_ram_ptrs.c" \
    "$WORK/test_self_sp.c" \
    "$WORK/test_unaligned.c" \
    "$WORK/test_overlay.c" \
    "$WORK/test_rules.c" \
    -o "$WORK/unit_runner"
"$WORK/unit_runner"

echo "=== 5. Live 64-bit lowering proof on real decomp files ==="
DECOMP_DIR="${BOF3_DECOMP_DIR:-/home/rcorreia/projects/bof3/decomp}"
if [ -d "$DECOMP_DIR/src" ] && [ -d "$DECOMP_DIR/include" ]; then
    DECOMP_FLAGS=(
        -DBOF3_PORT
        -DHAND_ASM_MODEL=1
        -DLANGUAGE_C
        -D_LANGUAGE_C
        -include "$PORT_ROOT/src/game/bof3_port.h"
        -I"$PORT_ROOT/src/game/compat"
        -I"$DECOMP_DIR/src"
        -I"$DECOMP_DIR/include"
        -isystem "$DECOMP_DIR/include/psyq"
    )

    REAL_FILES=(
        "src/engine/sys/boot/boot.c"
        "src/engine/emi/loader/emi.c"
        "src/engine/cd/drive/cd_on_ready.c"
        "src/overlays/battle/battle/03/battle_result.c"
        "src/engine/area/map/area_scene_draw.c"
        "src/overlays/battle/battle/03/battle_turns.c"
        "src/overlays/battle/battle/15/battle_range.c"
        "src/engine/ui/text/ui_text_draw.c"
    )

    for rel in "${REAL_FILES[@]}"; do
        src="$DECOMP_DIR/$rel"
        base="$(basename "$rel")"
        extra=(--config "$TOOL_ROOT/bof3_lower.toml")
        if [ "$base" = "battle_result.c" ]; then
            extra+=(--overlay battle_03)
        fi
        "$LOWER" --verbose "${extra[@]}" -o "$WORK/real_$base" "$src" -- \
            -I"$(dirname "$src")" "${DECOMP_FLAGS[@]}"
        clang -m64 -std=c99 -w -I"$RT_INC" -c "$WORK/real_$base" -o "$WORK/real_$base.o"
        echo "PASS real_decomp_64bit: $rel"
    done
else
    echo "SKIP live decomp proof (decomp directory not found at $DECOMP_DIR)"
fi

echo "ALL BOF3_LOWER TESTS PASSED"
