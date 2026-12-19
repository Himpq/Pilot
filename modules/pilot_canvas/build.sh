#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
MODULE_DIR="$ROOT/modules/pilot_canvas"
BUILD_DIR="$ROOT/build"
SYSROOT="${PILOT_A6700_SYSROOT:-/home/cameraemu/.cache/a6700-kernel-20230712/a6700-original-boot/pilot-merged-root-test}"
CC="${AARCH64_CC:-aarch64-linux-gnu-gcc-11}"
OUT="${1:-$BUILD_DIR/pilot_canvas.so}"
EXTRA_CFLAGS=()
if [[ "${PILOT_MODEL:-}" == "a7c2" ]]; then
    EXTRA_CFLAGS+=("-DPILOT_MODEL_A7C2")
fi
if [[ "${PILOT_CP_PROBE:-0}" == "1" ]]; then
    EXTRA_CFLAGS+=("-DPILOT_A7C2_CP_PROBE")
fi
TMP="$(mktemp -d /tmp/pilot-canvas.XXXXXX)"
trap 'rm -rf "$TMP"' EXIT

SRCS=(
    pilot_canvas.c
    canvas_target.c
    targets/target_a6700.c
    targets/target_a7c2.c
    canvas_core.c
    canvas_text.c
    canvas_panel.c
    canvas_layout.c
    canvas_cp_sensors.c
    canvas_scope_widget.c
    canvas_scope_raster.c
    canvas_scope_trace.c
    canvas_focal_widget.c
    canvas_status_widget.c
    canvas_focus_distance_widget.c
    canvas_texture_overlay.c
    canvas_shutter_input.c
)

mkdir -p "$(dirname "$OUT")"
OBJS=()
for src in "${SRCS[@]}"; do
    obj="$TMP/${src%.c}.o"
    mkdir -p "$(dirname "$obj")"
    "$CC" --sysroot="$SYSROOT" -std=c11 -O2 -march=armv8-a -mno-outline-atomics \
        -fno-stack-protector -fPIC -fvisibility=hidden -Wall -Wextra -Werror \
        "${EXTRA_CFLAGS[@]}" \
        -I "$ROOT/patch" -I "$ROOT/modules/menu_ui" -I "$MODULE_DIR" \
        -c "$MODULE_DIR/$src" -o "$obj"
    OBJS+=("$obj")
done

"$CC" --sysroot="$SYSROOT" -shared -nostdlib -Wl,-soname,pilot_canvas.so \
    -Wl,--no-undefined -Wl,--no-as-needed -Wl,--build-id=none \
    -L"$SYSROOT/lib" -o "$OUT" "${OBJS[@]}" \
    -l:libpthread.so.0 -l:libdl.so.2 -l:libc.so.6 -lgcc

grep -q 'pilot_canvas_probe_v1' <<<"$(readelf -sW "$OUT")"
sha256sum "$OUT"
stat -c '%n %s bytes' "$OUT"
