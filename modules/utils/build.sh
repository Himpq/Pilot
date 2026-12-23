#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Himpq and Pilot contributors
# SPDX-License-Identifier: MIT
# Pilot: https://github.com/Himpq/Pilot
# Research: https://github.com/Himpq/FireHydrant (see Pilot NOTICE.md)
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
MOD="$ROOT/modules/utils"
SYSROOT=${PILOT_A6700_SYSROOT:-/home/cameraemu/.cache/a6700-kernel-20230712/a6700-original-boot/pilot-merged-root-test}
CC=${AARCH64_CC:-aarch64-linux-gnu-gcc-11}
OUT=${1:-$ROOT/build/pilot_utils.so}
TMP=$(mktemp -d /tmp/pilot-utils.XXXXXX)
trap 'rm -rf "$TMP"' EXIT

COMMON=(--sysroot="$SYSROOT" -std=c11 -O2 -march=armv8-a -mno-outline-atomics -fno-stack-protector -fPIC -fvisibility=hidden -Wall -Wextra -Werror)
LINK=(--sysroot="$SYSROOT" -shared -nostdlib -Wl,--no-undefined -Wl,--no-as-needed -Wl,--build-id=none -L"$SYSROOT/lib")
LIBS=(-l:libpthread.so.0 -l:libdl.so.2 -l:libc.so.6 -lgcc)

INCS=(-I "$ROOT/patch" -I "$ROOT/sdk" -I "$ROOT/modules/menu_ui" -I "$MOD")

for src in pilot_utils.c util_sd_speed.c util_shutter_off.c util_cine_ei.c util_flex_exposure.c util_ftp.c util_fl23.c; do
    "$CC" "${COMMON[@]}" "${INCS[@]}" -c "$MOD/$src" -o "$TMP/${src%.c}.o"
done

mkdir -p "$(dirname "$OUT")"
"$CC" "${LINK[@]}" -Wl,-soname,pilot_utils.so \
    -o "$OUT" \
    "$TMP/pilot_utils.o" \
    "$TMP/util_sd_speed.o" \
    "$TMP/util_shutter_off.o" \
    "$TMP/util_cine_ei.o" \
    "$TMP/util_flex_exposure.o" \
    "$TMP/util_ftp.o" \
    "$TMP/util_fl23.o" \
    "${LIBS[@]}"

ELF_HEADER="$(readelf -h "$OUT")"
ELF_DYNAMIC="$(readelf -d "$OUT")"
ELF_SYMBOLS="$(readelf -sW "$OUT")"
grep -q AArch64 <<<"$ELF_HEADER"
if grep -q '(TEXTREL)' <<<"$ELF_DYNAMIC"; then exit 1; fi
grep -q 'pilot_module_init' <<<"$ELF_SYMBOLS"
verify=(python3 "$ROOT/tools/verify_module_release.py" utils "$OUT")
if [[ -v PILOT_RELEASE_TAG ]]; then
    "${verify[@]}" --release-tag "$PILOT_RELEASE_TAG"
else
    "${verify[@]}" --inspect
fi
sha256sum "$OUT"
stat -c 'size_bytes=%s' "$OUT"
