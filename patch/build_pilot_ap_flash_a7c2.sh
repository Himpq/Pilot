#!/usr/bin/env bash
# Build the AP flash writer for ILCE-7CM2 (A7C II) 2.01.
# The generic writer defaults to A6700's /usr/lib/pilot.so and
# A6700PILOTFLASH header; A7C II needs the model-specific path and header.
set -euo pipefail

root=$(cd "$(dirname "$0")/.." && pwd)
cc=${PILOT_CC:-aarch64-linux-gnu-gcc}
out=${PILOT_FLASH_OUT:-$root/patch/pilot_ap_flash_a7c2.so}

"$cc" -std=c11 -Os -march=armv8-a -fPIC -fvisibility=hidden \
    -fno-stack-protector -fno-builtin -Wall -Wextra -Werror \
    -DPILOT_BOOTSTRAP_PATH='"/usr/lib/pilot.so"' \
    -DPILOT_FLASH_HEADER='"A7C2PILOTFLASH\n"' \
    -shared -nostdlib -Wl,-init,_init -Wl,--no-undefined -Wl,--build-id=none \
    -Wl,-z,max-page-size=4096 \
    -o "$out" "$root/patch/pilot_ap_flash.c"
readelf -h "$out" | grep -q AArch64
readelf -d "$out" | grep -q '(INIT)'
if readelf -d "$out" | grep -q '(NEEDED)'; then
    echo "unexpected dynamic dependency: $out" >&2
    exit 1
fi
strings -a "$out" | grep -q '/usr/lib/pilot.so'
strings -a "$out" | grep -q 'A7C2PILOTFLASH'
sha256sum "$out"
