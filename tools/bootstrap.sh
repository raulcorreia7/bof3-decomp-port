#!/usr/bin/env bash
# Fetches PsyZ, toml++, minicoro, Dear ImGui and bof3-decomp at their pinned commits, and the SDL3 PsyZ builds against.
set -euo pipefail
cd "$(dirname "$0")/.."
if [ "${CI:-}" = "true" ]; then
  git submodule update --init --depth 1 third_party/psyz third_party/tomlplusplus third_party/minicoro third_party/imgui third_party/bof3-decomp
  git -C third_party/psyz submodule update --init --depth 1 external/SDL
else
  git submodule update --init third_party/psyz third_party/tomlplusplus third_party/minicoro third_party/imgui third_party/bof3-decomp
  git -C third_party/psyz submodule update --init external/SDL
fi
