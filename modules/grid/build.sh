#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Himpq and Pilot contributors
# SPDX-License-Identifier: GPL-3.0-only
# Pilot: https://github.com/Himpq/Pilot
#
# Build pilot_grid.so for the Sony ILCE-6700 (firmware 2.00).
#
# The module has three translation units:
#   pilot_grid_geom.c  — guide geometry and the RGBA4444 rasteriser (no SDK)
#   pilot_grid.c       — pilot_canvas shared-layer plumbing
#   pilot_grid_main.c  — module entry, MenuUI registration, config
#
# pilot_canvas is never linked: every symbol it provides is resolved with
# dlsym at call time, so the module loads and stays inert even when
# pilot_canvas.so is absent. Only its public header is needed to compile.
#
# Set AARCH64_CC to a cross compiler if aarch64-linux-gnu-gcc-11 is not on PATH,
# and PILOT_A6700_SYSROOT to a rootfs containing the camera's libc 2.25.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
MOD="$ROOT/modules/grid"
SYSROOT=${PILOT_A6700_SYSROOT:-/home/cameraemu/.cache/a6700-kernel-20230712/a6700-original-boot/pilot-merged-root-test}
CC=${AARCH64_CC:-aarch64-linux-gnu-gcc-11}
OUT=${1:-$ROOT/build/pilot_grid.so}
TMP=$(mktemp -d /tmp/pilot-grid.XXXXXX)
trap 'rm -rf "$TMP"' EXIT

COMMON=(--sysroot="$SYSROOT" -std=c11 -O2 -march=armv8-a -mno-outline-atomics -fno-stack-protector -fPIC -fvisibility=hidden -Wall -Wextra -Werror)
LINK=(--sysroot="$SYSROOT" -shared -nostdlib -Wl,--no-undefined -Wl,--no-as-needed -Wl,--build-id=none -L"$SYSROOT/lib")
LIBS=(-l:libpthread.so.0 -l:libdl.so.2 -l:libc.so.6 -lgcc)

INCS=(-I "$ROOT/patch" -I "$ROOT/sdk" -I "$ROOT/modules/menu_ui" -I "$ROOT/modules/pilot_canvas" -I "$MOD")

for src in pilot_grid_geom.c pilot_grid.c pilot_grid_main.c; do
    "$CC" "${COMMON[@]}" "${INCS[@]}" -c "$MOD/$src" -o "$TMP/${src%.c}.o"
done

mkdir -p "$(dirname "$OUT")"
"$CC" "${LINK[@]}" -Wl,-soname,pilot_grid.so \
    -o "$OUT" \
    "$TMP/pilot_grid_geom.o" \
    "$TMP/pilot_grid.o" \
    "$TMP/pilot_grid_main.o" \
    "${LIBS[@]}"

ELF_HEADER="$(readelf -h "$OUT")"
ELF_DYNAMIC="$(readelf -d "$OUT")"
ELF_SYMBOLS="$(readelf -sW "$OUT")"
grep -q AArch64 <<<"$ELF_HEADER"
if grep -q '(TEXTREL)' <<<"$ELF_DYNAMIC"; then exit 1; fi
grep -q 'pilot_module_init' <<<"$ELF_SYMBOLS"
verify=(python3 "$ROOT/tools/verify_module_release.py" grid "$OUT")
if [[ -v PILOT_RELEASE_TAG ]]; then
    "${verify[@]}" --release-tag "$PILOT_RELEASE_TAG"
else
    "${verify[@]}" --inspect
fi
sha256sum "$OUT"
stat -c 'size_bytes=%s' "$OUT"
