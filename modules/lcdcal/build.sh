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
if [[ ${PILOT_LCDCAL_QEMU:-0} == 1 ]]; then name=lcdcal.so; cc+=(-DLCDCAL_QEMU); fi
if [[ ${PILOT_LCDCAL_SWEEP:-0} == 1 ]]; then
    [[ $name == lcdcal.so && $# == 1 ]] || exit 2
    cc+=(-DLCDCAL_SWEEP)
fi
out=${1:-"$root/build/$name"}
mkdir -p "$(dirname "$out")"
"${cc[@]}" -DLCDCAL_MODULE_NAME=\"$name\" -std=c11 -Wall -Wextra -Werror -O2 -fPIC -fvisibility=hidden \
    -fno-stack-protector -mno-outline-atomics -shared -Wl,-soname,"$name" \
    -I"$root/patch" -I"$root/sdk" -I"$root/modules/menu_ui" \
    "$root/modules/lcdcal/src/lcdcal.c" -lpthread -ldl -lm -lc -o "$out"
