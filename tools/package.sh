#!/usr/bin/env bash
# Packages a configured and built CMake tree into release archives with CPack.
#
# Usage: tools/package.sh BUILD_DIR [all|enhanced|classic]
#   enhanced    bof3-enhanced with the port's enhancements, README.md, NOTICE and LICENSE.
#   classic  bof3-classic, the faithful PS1 frontend, with docs/chocolate.md and LICENSE.
# Archives land in BUILD_DIR/dist; their paths are printed one per line on stdout.
set -euo pipefail

if [ "$#" -lt 1 ] || [ "$#" -gt 2 ]; then
    echo "Usage: $0 BUILD_DIR [all|enhanced|classic]" >&2
    exit 2
fi

build_dir="$(cd "$1" && pwd)"
flavor="${2:-all}"
config="$build_dir/CPackConfig.cmake"
dist="$build_dir/dist"

case "$flavor" in
    all | enhanced | classic) ;;
    *)
        echo "Unknown flavor '$flavor' (want all, enhanced or classic)" >&2
        exit 2
        ;;
esac
if [ ! -f "$config" ]; then
    echo "No CPackConfig.cmake in $build_dir; configure and build it first" >&2
    exit 1
fi

# CPack on Windows (MSYS2) wants mixed paths inside CPACK_INSTALL_CMAKE_PROJECTS.
native_dir="$build_dir"
if command -v cygpath >/dev/null 2>&1; then
    native_dir="$(cygpath -m "$build_dir")"
fi

base="$(sed -n 's/^set(CPACK_PACKAGE_FILE_NAME "\(.*\)")$/\1/p' "$config")"
if [ -z "$base" ]; then
    echo "CPACK_PACKAGE_FILE_NAME is missing from $config" >&2
    exit 1
fi

[ -d "$dist" ] && find "$dist" -mindepth 1 -maxdepth 1 -name 'bof3*' -exec rm -rf -- {} +
mkdir -p "$dist"

if [ "$flavor" = all ] || [ "$flavor" = enhanced ]; then
    cpack --config "$config" -B "$dist" >&2
fi
if [ "$flavor" = all ] || [ "$flavor" = classic ]; then
    cpack --config "$config" -B "$dist" \
        -D CPACK_PACKAGE_NAME=bof3-classic \
        -D CPACK_PACKAGE_FILE_NAME="bof3-classic-${base#bof3-enhanced-}" \
        -D CPACK_INSTALL_CMAKE_PROJECTS="$native_dir;bof3-port;chocolate;/" >&2
fi

find "$dist" -maxdepth 1 -type f \( -name 'bof3*.tar.gz' -o -name 'bof3*.zip' \) | sort
