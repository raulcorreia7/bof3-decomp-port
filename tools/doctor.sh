#!/usr/bin/env bash
# Reports what building and running the port needs, and what is missing, one line each.
decomp=$1
ok() { printf '  ok       %s\n' "$1"; }
missing() { printf '  MISSING  %s: %s\n' "$1" "$2"; status=1; }
status=0
echo "Host tools:"
for tool in meson ninja python3 git objcopy uvx; do
    if command -v "$tool" >/dev/null; then ok "$tool"; else missing "$tool" "install it with your package manager"; fi
done
if echo 'int main(void){return 0;}' | cc -m32 -x c - -o /dev/null 2>/dev/null; then ok "32-bit C compiler (cc -m32)"
else missing "32-bit C compiler" "install multilib GCC (gcc-multilib, lib32-gcc-libs)"; fi
if command -v cargo >/dev/null; then ok "cargo (the slice's reference frames)"
else printf '  optional cargo: the slice compares against the interpreter only when it is there\n'; fi
echo "Sources:"
if [ -f third_party/psyz/psyz/CMakeLists.txt ] && [ -f third_party/tomlplusplus/include/toml++/toml.hpp ] && [ -f third_party/minicoro/minicoro.h ]; then ok "submodules"
else missing "submodules" "run make setup"; fi
if [ -f "$decomp/build/meson/compile_commands.json" ]; then
    ok "decomp at $decomp"
    elf="$decomp/build/meson/exe+slus_004_22.elf"
    newest=$(git -C "$decomp" log -1 --format=%ct 2>/dev/null || echo 0)
    changed=$(git -C "$decomp" diff --name-only HEAD -- src include config 2>/dev/null | head -1)
    if [ ! -f "$elf" ] || [ "$(stat -c %Y "$elf")" -lt "$newest" ] || [ -n "$changed" ]; then
        missing "decomp ELFs current" "older than the decomp's sources: run make build in $decomp"
    else ok "decomp ELFs current"; fi
else missing "decomp" "set BOF3_DECOMP_DIR to a bof3-decomp checkout that has run its setup and build (core and tests build without it)"; fi
echo "Disc:"
if [ -n "${BOF3_DISC:-}" ] && [ -e "$BOF3_DISC" ]; then ok "BOF3_DISC=$BOF3_DISC"
else printf '  not set  BOF3_DISC: the slice needs your Breath of Fire III (USA) .cue\n'; fi
exit $status
