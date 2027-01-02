#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Himpq and Pilot contributors
# SPDX-License-Identifier: GPL-3.0-only
# Pilot: https://github.com/Himpq/Pilot
#
# Build pilot_wifi5g.so for the Sony ILCE-6700 (firmware 2.00).
#
# The module has four translation units:
#   pilot_wifi5g_common.c — /proc/self/maps file-offset parser + SHA-256 (no SDK)
#   pilot_wifi5g_tool.c   — patch engine, guard and rollback logic (no camera)
#   pilot_wifi5g_hal.c    — the five libc/mprotect operations the engine calls
#   pilot_wifi5g_main.c   — module entry, MenuUI registration, config, worker
#
# Set AARCH64_CC to a cross compiler if aarch64-linux-gnu-gcc-11 is not on PATH,
# and PILOT_A6700_SYSROOT to a rootfs containing the camera's libc 2.25.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
MOD="$ROOT/modules/wifi5g"
SYSROOT=${PILOT_A6700_SYSROOT:-/home/cameraemu/.cache/a6700-kernel-20230712/a6700-original-boot/pilot-merged-root-test}
CC=${AARCH64_CC:-aarch64-linux-gnu-gcc-11}
OUT=${1:-$ROOT/build/pilot_wifi5g.so}
TMP=$(mktemp -d /tmp/pilot-wifi5g.XXXXXX)
trap 'rm -rf "$TMP"' EXIT

COMMON=(--sysroot="$SYSROOT" -std=c11 -O2 -march=armv8-a -mno-outline-atomics -fno-stack-protector -fPIC -fvisibility=hidden -Wall -Wextra -Werror)
LINK=(--sysroot="$SYSROOT" -shared -nostdlib -Wl,--no-undefined -Wl,--no-as-needed -Wl,--build-id=none -L"$SYSROOT/lib")
LIBS=(-l:libpthread.so.0 -l:libdl.so.2 -l:libc.so.6 -lgcc)

INCS=(-I "$ROOT/patch" -I "$ROOT/sdk" -I "$ROOT/modules/menu_ui" -I "$MOD")

for src in pilot_wifi5g_common.c pilot_wifi5g_tool.c pilot_wifi5g_hal.c pilot_wifi5g_main.c; do
    "$CC" "${COMMON[@]}" "${INCS[@]}" -c "$MOD/$src" -o "$TMP/${src%.c}.o"
done

mkdir -p "$(dirname "$OUT")"
"$CC" "${LINK[@]}" -Wl,-soname,pilot_wifi5g.so \
    -o "$OUT" \
    "$TMP/pilot_wifi5g_common.o" \
    "$TMP/pilot_wifi5g_tool.o" \
    "$TMP/pilot_wifi5g_hal.o" \
    "$TMP/pilot_wifi5g_main.o" \
    "${LIBS[@]}"

ELF_HEADER="$(readelf -h "$OUT")"
ELF_DYNAMIC="$(readelf -d "$OUT")"
ELF_SYMBOLS="$(readelf -sW "$OUT")"
grep -q AArch64 <<<"$ELF_HEADER"
if grep -q '(TEXTREL)' <<<"$ELF_DYNAMIC"; then exit 1; fi
grep -q 'pilot_module_init' <<<"$ELF_SYMBOLS"
verify=(python3 "$ROOT/tools/verify_module_release.py" wifi5g "$OUT")
if [[ -v PILOT_RELEASE_TAG ]]; then
    "${verify[@]}" --release-tag "$PILOT_RELEASE_TAG"
else
    "${verify[@]}" --inspect
fi
sha256sum "$OUT"
stat -c 'size_bytes=%s' "$OUT"
