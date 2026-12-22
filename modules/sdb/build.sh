#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Himpq and Pilot contributors
# SPDX-License-Identifier: MIT
# Pilot: https://github.com/Himpq/Pilot
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
SYSROOT=${PILOT_A6700_SYSROOT:-/home/cameraemu/.cache/a6700-kernel-20230712/a6700-original-boot/pilot-merged-root-test}
OUT=${1:-$ROOT/build/release-work/sdb/pilot/pilot_sdb.so}
mkdir -p "$(dirname "$OUT")"
"${AARCH64_CC:-aarch64-linux-gnu-gcc-11}" --sysroot="$SYSROOT" -std=c11 -O2 \
    -march=armv8-a -mno-outline-atomics -fno-stack-protector -fPIC -fvisibility=hidden \
    -Wall -Wextra -Werror -I"$ROOT/sdk" -I"$ROOT/patch" -I"$ROOT/modules/menu_ui" -I"$ROOT/tools/runtime" \
    "$ROOT/modules/sdb/pilot_sdb.c" "$ROOT/tools/runtime/pilot_sha256.c" -shared -nostdlib -Wl,--no-undefined \
    -Wl,-soname,pilot_sdb.so -L"$SYSROOT/lib" -o "$OUT" \
    -l:libpthread.so.0 -l:libdl.so.2 -l:libc.so.6 -lgcc
