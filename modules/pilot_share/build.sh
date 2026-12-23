#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Himpq and Pilot contributors
# SPDX-License-Identifier: GPL-3.0-only
# Pilot: https://github.com/Himpq/Pilot
# Research: https://github.com/Himpq/FireHydrant (see Pilot NOTICE.md)
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
SYSROOT=${PILOT_A6700_SYSROOT:-/home/cameraemu/.cache/a6700-kernel-20230712/a6700-original-boot/pilot-merged-root-test}
OUT=${1:-$ROOT/build/pilot_share.so}
WORK="$ROOT/build/release-work/sdb/probes"
CC=${AARCH64_CC:-aarch64-linux-gnu-gcc-11}

mkdir -p "$(dirname "$OUT")" "$WORK"

"$CC" --sysroot="$SYSROOT" -std=c11 -Os -mno-outline-atomics -Wall -Wextra -Werror \
    -I"$ROOT/sdk" -fno-stack-protector -nostdlib -pie -Wl,-e,worker -Wl,--no-undefined -Wl,-z,now \
    "$ROOT/modules/pilot_share/catshare/cs_ble_worker.c" -L"$SYSROOT/usr/lib" -L"$SYSROOT/lib" \
    -l:libbsa.so -l:libc.so.6 -lgcc -o "$WORK/cs_ble_worker"
(cd "$WORK" && aarch64-linux-gnu-objcopy -I binary -O elf64-littleaarch64 -B aarch64 \
    --rename-section .data=.rodata,alloc,load,readonly,data,contents cs_ble_worker cs_ble_worker.o)

inc=$(mktemp -d)
trap 'rm -f "$inc/openssl"; rmdir "$inc"' EXIT
ln -s /usr/include/openssl "$inc/openssl"

"$CC" --sysroot="$SYSROOT" -std=c11 -O2 -march=armv8-a -mno-outline-atomics \
    -fno-stack-protector -fPIC -fvisibility=hidden -Wall -Wextra -Werror \
    -I"$ROOT/sdk" -I"$ROOT/patch" -I"$ROOT/modules/sdb" -I"$inc" -idirafter /usr/include/x86_64-linux-gnu \
    "$ROOT/modules/pilot_share/pilot_share.c" "$WORK/cs_ble_worker.o" \
    -shared -Wl,-z,nodelete -Wl,-z,noexecstack -nostdlib -Wl,--no-undefined \
    -Wl,-soname,pilot_share.so -L"$SYSROOT/usr/lib" -L"$SYSROOT/lib" -o "$OUT" \
    -l:libInfraBluetoothCore.so -l:libInfraFsys.so -lssl -lcrypto -l:libz.so.1 \
    -l:libpthread.so.0 -l:libdl.so.2 -l:libc.so.6 -lgcc

ls -la "$OUT"
