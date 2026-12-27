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
sources=("$root/modules/lcdcal/src/lcdcal.c" "$root/modules/video_modes/video_mode_patches.c")
out=${1:-"$root/build/$name"}
dir=$(dirname "$out")
mkdir -p "$dir"
dir=$(mktemp -d "$dir/.lcdcal.XXXXXX")
trap 'rm -rf "$dir"' EXIT
source "$root/modules/lcdcal/tools/build_cp.sh"
build_lcdcal_cp "$dir"
cc+=(-I"$dir" -ffunction-sections -fdata-sections -Wl,--gc-sections)
"${cc[@]}" -std=c11 -Wall -Wextra -Werror -O2 -fPIC -fvisibility=hidden \
    -fno-stack-protector -mno-outline-atomics -shared -Wl,-soname,"$name" \
    -I"$root/patch" -I"$root/sdk" -I"$root/modules/menu_ui" \
    "${sources[@]}" -lpthread -ldl -lm -lc -o "$out"
