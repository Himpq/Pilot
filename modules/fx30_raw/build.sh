#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Himpq and Pilot contributors
# SPDX-License-Identifier: GPL-3.0-only
# Pilot: https://github.com/Himpq/Pilot | Research: https://github.com/Himpq/FireHydrant
# Build pilot_raw.so for FX30. Mirrors the menu_ui toolchain settings.
# Requires: PILOT_A6700_SYSROOT pointing at the extracted FX30 firmware root
# (the variable name is upstream convention; the FX30 libs live there too).
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
UPSTREAM="$ROOT/../.."
SYSROOT="${PILOT_A6700_SYSROOT:?set PILOT_A6700_SYSROOT to the extracted firmware root}"
CC="${AARCH64_CC:-aarch64-linux-gnu-gcc}"
MODEL_MACRO=PILOT_MODEL_FX30
OUT="${1:-$ROOT/build/pilot_raw.so}"

TMP="$(mktemp -d /tmp/pilot-raw.XXXXXX)"
trap 'rm -rf "$TMP"' EXIT

mkdir -p "$(dirname "$OUT")"
mode=${PILOT_RAW_NATIVE_ONLY:-2}
[[ $mode == 2 || $mode == 1 || $mode == 3 ]] || { echo "Use 1 (native), 2 (read-only monitor), or 3 (write-enabled monitor); legacy hook retired" >&2; exit 2; }
"$CC" -std=c11 -O3 -march=armv8-a -mno-outline-atomics \
    -fno-stack-protector -fPIC -fvisibility=hidden -ffunction-sections -fdata-sections -Wall -Wextra -Werror \
    -D"$MODEL_MACRO" -DPILOT_RAW_NATIVE_ONLY="$mode" \
    -I "$UPSTREAM/patch" -c "$ROOT/pilot_raw.c" \
    -o "$TMP/pilot_raw.o"

objects=("$TMP/pilot_raw.o")
if [[ $mode == 3 ]]; then
    "$CC" -std=c11 -O3 -march=armv8-a -mno-outline-atomics \
        -fno-stack-protector -fPIC -fvisibility=hidden -ffunction-sections -fdata-sections -Wall -Wextra -Werror \
        -D"$MODEL_MACRO" -I "$UPSTREAM/patch" -c "$ROOT/adc14.c" \
        -o "$TMP/adc14.o"
    objects+=("$TMP/adc14.o")
fi

"$CC" -shared -nostdlib -Wl,-soname,pilot_raw.so -Wl,--gc-sections \
    -Wl,--no-undefined -Wl,--no-as-needed -Wl,--build-id=none \
    -Wl,-z,max-page-size=0x1000 \
    -L"$SYSROOT/lib" -o "$OUT" "${objects[@]}" \
    -l:libpthread.so.0 -l:libdl.so.2 -l:libc.so.6 -lgcc

"${AARCH64_STRIP:-aarch64-linux-gnu-strip}" --strip-unneeded "$OUT"

readelf -h "$OUT" | grep -q AArch64
readelf -sW "$OUT" | grep -q pilot_module_init
if readelf -d "$OUT" | grep -q '(TEXTREL)'; then
    echo "text relocation found" >&2
    exit 1
fi
sha256sum "$OUT"
stat -c '%n %s bytes' "$OUT"
