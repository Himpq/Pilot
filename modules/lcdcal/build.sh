#!/usr/bin/env bash
set -euo pipefail
root=$(cd "$(dirname "$0")/../.." && pwd)
if [[ -n ${AARCH64_CC:-} ]]; then
    cc=("$AARCH64_CC" --sysroot="${PILOT_A6700_SYSROOT:?}")
else
    cc=(zig cc -target aarch64-linux-gnu.2.17)
    export ZIG_GLOBAL_CACHE_DIR="${ZIG_GLOBAL_CACHE_DIR:-$root/build/zig-cache}"
fi
name=pilot_lcdcal.so
if [[ ${PILOT_LCDCAL_QEMU:-0} == 1 ]]; then
    name=lcdcal.so
    cc+=(-DLCDCAL_QEMU)
fi
if [[ ${PILOT_LCDCAL_SWEEP:-0} == 1 ]]; then
    [[ $name == lcdcal.so && $# == 1 ]] || exit 2
    cc+=(-DLCDCAL_SWEEP)
fi
sources=("$root/modules/lcdcal/src/lcdcal.c" "$root/modules/video_modes/video_mode_patches.c")
out=${1:-"$root/build/$name"}
dir=$(dirname "$out")
mkdir -p "$dir"
dir=$(mktemp -d "$dir/.lcdcal.XXXXXX")
trap 'rm -rf "$dir"' EXIT
source "$root/modules/lcdcal/tools/build_cp.sh"
if [[ $name == lcdcal.so ]]; then
    build_lcdcal_cp "$dir" -DLCDCAL_QEMU
else
    build_lcdcal_cp "$dir"
fi
cc+=(-I"$dir" -ffunction-sections -fdata-sections -Wl,--gc-sections)
"${cc[@]}" -DLCDCAL_MODULE_NAME=\"$name\" -std=c11 -Wall -Wextra -Werror -O2 -fPIC -fvisibility=hidden \
    -fno-stack-protector -mno-outline-atomics -shared -Wl,-soname,"$name" \
    -I"$root/patch" -I"$root/sdk" -I"$root/modules/menu_ui" \
    "${sources[@]}" -lpthread -ldl -lm -lc -o "$out"
