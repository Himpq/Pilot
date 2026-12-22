#!/usr/bin/env bash
# Execute the generated AArch64 suspend/resume stubs under qemu-user.
# Needs aarch64-linux-gnu-gcc and qemu-aarch64; no camera sysroot is needed
# because this only tests the stub logic, not the camera libc/libWlanResource.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
MODULE_DIR="$ROOT/modules/sdb"
CC="${AARCH64_CC:-aarch64-linux-gnu-gcc}"
QEMU="${QEMU_AARCH64:-qemu-aarch64}"
QEMU_LIB="${QEMU_LIB:-/usr/aarch64-linux-gnu}"
TMP="$(mktemp -d /tmp/pilot-sdb-qemu.XXXXXX)"
trap 'rm -rf "$TMP"' EXIT

command -v "$CC" >/dev/null 2>&1 || { echo "need $CC" >&2; exit 1; }
command -v "$QEMU" >/dev/null 2>&1 || { echo "need $QEMU" >&2; exit 1; }
[ -e "$QEMU_LIB/lib/libc.so.6" ] || { echo "need AArch64 user-mode libc at $QEMU_LIB/lib" >&2; exit 1; }

"$CC" -std=c11 -O2 -Wall -Wextra -Werror -DPILOT_MODEL_A7C2 \
    -I"$ROOT/sdk" -I"$ROOT/patch" -I"$ROOT/modules/sdb" -I"$MODULE_DIR" \
    "$MODULE_DIR/tests/test_wifi_trampoline_aarch64.c" \
    -o "$TMP/test_wifi_trampoline_aarch64"
"$QEMU" -L "$QEMU_LIB" "$TMP/test_wifi_trampoline_aarch64"

"$CC" -shared -nostdlib -fPIC -Wl,-soname,libWlanResource.so \
    -Wl,--build-id=none -Wl,--no-undefined \
    "$MODULE_DIR/tests/mock_libwlanresource.S" \
    -o "$TMP/libWlanResource.so"
"$CC" -std=c11 -O2 -Wall -Wextra -Werror -DPILOT_MODEL_A7C2 \
    -I"$ROOT/sdk" -I"$ROOT/patch" -I"$ROOT/modules/sdb" -I"$MODULE_DIR" \
    "$MODULE_DIR/tests/test_wifi_hook_install_aarch64.c" \
    -ldl -o "$TMP/test_wifi_hook_install_aarch64"
"$QEMU" -L "$QEMU_LIB" "$TMP/test_wifi_hook_install_aarch64" "$TMP/libWlanResource.so"
