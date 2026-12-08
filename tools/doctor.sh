#!/usr/bin/env bash
# Reports what building and running the port needs, and what is missing, one line each.
decomp=${1:-third_party/bof3-decomp}
ok() { printf '  ok       %s\n' "$1"; }
missing() { printf '  MISSING  %s: %s\n' "$1" "$2"; status=1; }
status=0
echo "Host tools:"
for tool in cmake ninja python3 git uvx; do
    if command -v "$tool" >/dev/null; then ok "$tool"; else missing "$tool" "install it with your package manager"; fi
done
if command -v c++ >/dev/null || command -v g++ >/dev/null || command -v clang++ >/dev/null; then ok "C++20 compiler"
else missing "C++20 compiler" "install g++ or clang++"; fi
if command -v cargo >/dev/null; then ok "cargo (the slice's reference frames)"
else printf '  optional cargo: the slice compares against the interpreter only when it is there\n'; fi
echo "Sources:"
if [ -f third_party/psyz/psyz/CMakeLists.txt ] && [ -f third_party/psyz/external/SDL/CMakeLists.txt ] && [ -f third_party/tomlplusplus/include/toml++/toml.hpp ] && [ -f third_party/minicoro/minicoro.h ] && [ -f third_party/imgui/imgui.h ]; then ok "submodules"
else missing "submodules" "run make setup"; fi
if [ -f "$decomp/exports/port_manifest.json" ]; then
    ok "decomp at $decomp"
else missing "decomp" "set BOF3_DECOMP_DIR to a bof3-decomp checkout holding exports/port_manifest.json (core and tests build without it)"; fi
echo "Disc:"
if [ -n "${BOF3_DISC:-}" ] && [ -e "$BOF3_DISC" ]; then ok "BOF3_DISC=$BOF3_DISC"
else printf '  not set  BOF3_DISC: the slice needs your Breath of Fire III (USA) .cue\n'; fi
exit $status
