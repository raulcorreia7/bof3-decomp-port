#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.." || exit 1

out="src/psx/shaders/psx_spv.h"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

{
    echo "// clang-format off"
    echo "#pragma once"
    echo "#include <cstddef>"
    echo "#include <cstdint>"
    echo ""
    echo "namespace bof3"
    echo "{"
    for entry in \
        "psx.vert:kPsxVertSpv" \
        "psx.frag:kPsxFragSpv" \
        "clear.vert:kClearVertSpv" \
        "clear.frag:kClearFragSpv"; do
        shader=${entry%%:*}
        sym=${entry##*:}
        stage=${shader##*.}
        glslangValidator -V --target-env vulkan1.0 -S "$stage" \
            "src/psx/shaders/${shader}.glsl" -o "$tmp/${shader}.spv" >/dev/null
        echo "inline constexpr std::uint8_t ${sym}[] = {"
        xxd -i < "$tmp/${shader}.spv"
        echo "};"
        echo "inline constexpr std::size_t ${sym}Len = sizeof(${sym});"
        echo ""
    done
    echo "}"
} > "$out"
