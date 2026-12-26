#!/usr/bin/env bash
# Host-side checks for the A7 C II SDB port.  No camera, Wi-Fi or sysroot
# needed: the startup gate is compiled with SDB_HOST_TEST and the stack/socket
# constructors are wrapped so no socket or worker thread can escape.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
MODULE_DIR="$ROOT/modules/sdb"
CC="${HOST_CC:-gcc}"
TMP="$(mktemp -d /tmp/pilot-sdb-tests.XXXXXX)"
trap 'rm -rf "$TMP"' EXIT

echo "host compiler: $($CC --version | head -1)"

"$CC" -std=c11 -O2 -g -Wall -Wextra -Werror \
    -DPILOT_MODEL_A7C2 \
    -I"$ROOT/sdk" -I"$ROOT/patch" -I"$ROOT/modules/menu_ui" \
    -I"$ROOT/tools/runtime" -I"$MODULE_DIR" \
    "$MODULE_DIR/tests/test_sdb_startup_gate.c" \
    "$ROOT/tools/runtime/pilot_sha256.c" \
    -Wl,--wrap=pthread_create -Wl,--wrap=socket \
    -pthread -ldl -o "$TMP/test_sdb_startup_gate"

# The 12 cases exercised by the upstream Pilot-SDB startup gate.
SCENARIOS=(
    valid
    no-byte-reader
    missing-file
    missing-token
    empty-token
    spaces
    control
    duplicate
    missing-psk
    embedded-nul
    long-token
    oversized-file
)
for scenario in "${SCENARIOS[@]}"; do
    "$TMP/test_sdb_startup_gate" "$scenario"
done

echo "SDB host startup gate: ${#SCENARIOS[@]}/${#SCENARIOS[@]} passed"

"$CC" -std=c11 -O2 -g -Wall -Wextra -Werror \
    -DPILOT_MODEL_A7C2 \
    -I"$ROOT/sdk" -I"$ROOT/patch" -I"$ROOT/tools/runtime" -I"$MODULE_DIR" \
    "$MODULE_DIR/tests/test_wifi_adapter.c" \
    -pthread -ldl -o "$TMP/test_wifi_adapter"
"$TMP/test_wifi_adapter"

"$CC" -std=c11 -O2 -g -Wall -Wextra -Werror \
    -DPILOT_MODEL_A7C2 \
    -I"$ROOT/sdk" -I"$ROOT/patch" -I"$ROOT/modules/menu_ui" \
    -I"$ROOT/tools/runtime" -I"$MODULE_DIR" \
    "$MODULE_DIR/tests/test_sdb_restart.c" \
    "$ROOT/tools/runtime/pilot_sha256.c" \
    -Wl,--wrap=pthread_create -pthread -ldl -o "$TMP/test_sdb_restart"
"$TMP/test_sdb_restart"
