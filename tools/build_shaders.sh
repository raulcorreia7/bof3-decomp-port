#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.." || exit 1

out="src/frontend/shaders/psx_spv.h"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

{
    echo "// clang-format off"
    echo "#pragma once"
    echo "#include <cstddef>"
    echo "#include <cstdint>"
    echo ""
    echo "namespace frontend"
    echo "{"
    for entry in \
        "psx.vert:kPsxVertSpv" \
        "psx.frag:kPsxFragSpv" \
        "clear.vert:kClearVertSpv" \
        "clear.frag:kClearFragSpv" \
        "present.vert:kPresentVertSpv" \
        "present.frag:kPresentFragSpv" \
        "post_fxaa.frag:kPostFxaaFragSpv" \
        "post_crt.frag:kPostCrtFragSpv" \
        "post_crt_heavy.frag:kPostCrtHeavyFragSpv" \
        "post_ntsc.frag:kPostNtscFragSpv" \
        "post_lcd.frag:kPostLcdFragSpv" \
        "post_deband.frag:kPostDebandFragSpv" \
        "post_chroma.frag:kPostChromaFragSpv" \
        "post_downsample.frag:kPostDownsampleFragSpv" \
        "post_fsr_easu.frag:kPostFsrEasuFragSpv" \
        "post_fsr_rcas.frag:kPostFsrRcasFragSpv" \
        "post_smaa_edge.frag:kPostSmaaEdgeFragSpv" \
        "post_smaa_weight.frag:kPostSmaaWeightFragSpv" \
        "post_smaa_blend.frag:kPostSmaaBlendFragSpv" \
        "ui2d.vert:kUi2dVertSpv" \
        "ui2d.frag:kUi2dFragSpv"; do
        shader=${entry%%:*}
        sym=${entry##*:}
        stage=${shader##*.}
        glslangValidator -V --target-env vulkan1.0 -S "$stage" \
            "src/frontend/shaders/${shader}.glsl" -o "$tmp/${shader}.spv" >/dev/null
        if command -v spirv-opt >/dev/null 2>&1; then
            spirv-opt -Os --strip-debug "$tmp/${shader}.spv" -o "$tmp/${shader}.opt.spv"
            mv "$tmp/${shader}.opt.spv" "$tmp/${shader}.spv"
        fi
        echo "inline constexpr std::uint8_t ${sym}[] = {"
        xxd -i -c 32 < "$tmp/${shader}.spv"
        echo "};"
        echo "inline constexpr std::size_t ${sym}Len = sizeof(${sym});"
        echo ""
    done
    echo "}"
} > "$out"
