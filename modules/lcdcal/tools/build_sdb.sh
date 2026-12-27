#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../../.."
export ZIG_GLOBAL_CACHE_DIR="${ZIG_GLOBAL_CACHE_DIR:-$PWD/build/zig-cache}"
mkdir -p build/lcdcal-native
zig cc -target aarch64-linux-gnu.2.17 -std=c11 -O2 -fPIC -fvisibility=hidden \
    -fno-stack-protector -mno-outline-atomics -DPILOT_MODEL_A6700 \
    -Isdk -Ipatch -Imodules/sdb -shared -Wl,--no-undefined \
    modules/lcdcal/tools/sdb_panel.c -o build/lcdcal-native/lcd_panel.so -lc
